// The Golden Gate settings window (one window for everything) and the small
// confirm / about dialogs. Drawn with our own toolkit so it matches the theme.
// Left: a sidebar of pages. Right: rows of controls (switches, segmented
// choices, sliders, dropdowns).
#include "common.h"

enum Ctl { C_SWITCH, C_SEG, C_SLIDER, C_CHOICE, C_COLOR, C_BUTTON, C_LABEL, C_HEADER };

struct Row {
    Ctl type;
    std::wstring label, sub;
    std::function<int()> get;              // current value
    std::function<void(int)> set;          // on change
    std::vector<std::wstring> options;     // for seg/choice
    int min = 0, max = 100;                // for slider
    std::function<void()> click;           // for button
    D2D1_RECT_F rect;                      // filled at paint
    D2D1_RECT_F ctlRect;
    // sliders: shown after the value ("%", " px"), and an optional cheap live
    // preview while dragging. set() (save + apply everything) runs once on release.
    std::wstring unit;
    std::function<void(int)> preview;
    std::vector<int> stops;   // labelled detents: the knob sticks to the nearest one
    int step = 0;             // instead: moves in steps of this size, and the stops are only labels
    // colour rows: the swatches offered (empty = the accent presets). Two special
    // values: kColorAuto (drawn in the theme's grey) and kColorAccent (follows the
    // accent colour; drawn with a white ring so it reads apart from the presets)
    std::vector<unsigned> colors;
};
static const unsigned kColorAuto = 0, kColorAccent = 1;
// moving Opacity or Tint means glass again: the preset nearest to it
static void LeaveSolid() { if (g_set.glassPreset == 3) g_set.glassPreset = g_set.panelGlass < 33 ? 0 : g_set.panelGlass < 60 ? 1 : 2; }
static const std::vector<unsigned> kAccentPresets = {0x3478F6, 0x30D158, 0xFF9F0A, 0xFF375F, 0xBF5AF2, 0x64D2FF, 0xFFD60A, 0x8E8E93};
static const std::vector<unsigned> &SwatchesOf(const Row &r) { return r.colors.empty() ? kAccentPresets : r.colors; }

struct Page { std::wstring name, glyph; std::vector<Row> rows; };

struct SettingsWin : Surface {
    std::vector<Page> pages;
    int page = 0;
    int hotRow = -1;
    float scroll = 0, maxScroll = 0;   // maxScroll: measured while painting
    bool choiceOpen = false;
    int choiceRow = -1;
    void BuildPages();
    void OnPaint() override;
    void OnMouse(UINT msg, float x, float y, WPARAM wp) override;
    void OnKey(UINT vk) override { if (vk == VK_ESCAPE) Show(false); }
    LRESULT OnMessage(UINT m, WPARAM wp, LPARAM lp, bool &handled) override;
    float sidebarW = 180;
    static constexpr float kNavTop = 54;   // first sidebar entry (below the "Golden Gate" heading)
    Row *dragRow = nullptr;   // slider being dragged (mouse captured)
    int dragVal = 0, dragStart = 0;
    // the switch being flipped, for its short animation
    static constexpr float FLIP_MS = 220;
    static const UINT_PTR FLIP_TIMER = 7;
    const Row *flipRow = nullptr;
    ULONGLONG flipStart = 0;
    void Flip(const Row *r) { flipRow = r; flipStart = GetTickCount64(); SetTimer(hwnd, FLIP_TIMER, 10, nullptr); Invalidate(); }
    void SliderTo(float x);
    void EndSliderDrag();
};
static SettingsWin *g_settings = nullptr;
HWND SettingsHwnd() { return (g_settings && g_settings->Visible()) ? g_settings->hwnd : nullptr; }

// Apply settings without tearing down the whole UI on every click (that stole
// focus and made the window feel dead). Only restart what the change needs.
static void ApplyLive() {
    SaveSettings();
    UpdatePalette();
    MenuBarRefresh();
    DockRefresh();
    TaskbarApply();
    CaffeineSet(g_set.caffeine);
    if (g_settings && g_settings->hwnd) {
        BOOL dark = g_pal.dark;   // the Windows title bar follows light/dark too
        DwmSetWindowAttribute(g_settings->hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
        g_settings->Invalidate();
        SetForegroundWindow(g_settings->hwnd);   // keep the window interactive
    }
}

// The Bibata folders are named Bibata-<shape>-<tint>-Regular; Settings offers the
// parts as separate controls.
static const int kCursorSizes[] = {32, 48, 64, 96};
static const wchar_t *const kCursorShapes[] = {L"Modern", L"Original"};
static const wchar_t *const kCursorTints[] = {L"Classic", L"Ice", L"Amber"};
static int CursorPart(const wchar_t *const *names, int n) {
    for (int i = 0; i < n; i++) if (g_set.cursor.find(names[i]) != std::wstring::npos) return i;
    return 0;
}
static void SetCursorParts(int shape, int tint) {
    if (shape < 0 || shape > 1 || tint < 0 || tint > 2) return;
    g_set.cursor = std::wstring(L"Bibata-") + kCursorShapes[shape] + L"-" + kCursorTints[tint] + L"-Regular";
    ThemeApplyCursors();
    ApplyLive();
}

void SettingsWin::BuildPages() {
    pages.clear();
    // -------- Appearance
    Page ap; ap.name = L"Appearance"; ap.glyph = L"";
    ap.rows.push_back({C_SEG, L"Theme", L"Light, Dark, or follow the time of day",
        []() { return g_set.style; }, [](int v) { g_set.style = v; ThemeApply(true); ApplyLive(); },
        {L"Light", L"Dark", L"Auto"}});
    ap.rows.push_back({C_COLOR, L"Accent colour", L"Buttons, highlights and selections",
        []() { return (int)g_set.accent; }, [](int v) { g_set.accent = (unsigned)v; ThemeApply(true); ApplyLive(); }});
    ap.rows.push_back({C_SWITCH, L"Golden Gate wallpaper", L"Change the desktop to match light and dark",
        []() { return g_set.applyWallpaper; }, [](int v) { g_set.applyWallpaper = v; if (v) ThemeApply(true); ApplyLive(); }});
    ap.rows.push_back({C_HEADER, L"Pointer"});
    ap.rows.push_back({C_SEG, L"Style", L"Bibata Modern has rounded tips; Original has sharp ones",
        []() { return CursorPart(kCursorShapes, 2); },
        [](int v) { SetCursorParts(v, CursorPart(kCursorTints, 3)); },
        {L"Modern", L"Original"}});
    ap.rows.push_back({C_SEG, L"Colour", L"Classic is black, Ice is white, Amber is gold",
        []() { return CursorPart(kCursorTints, 3); },
        [](int v) { SetCursorParts(CursorPart(kCursorShapes, 2), v); },
        {L"Classic", L"Ice", L"Amber"}});
    ap.rows.push_back({C_SEG, L"Size", L"32, 48, 64 or 96 pixels, all drawn from Bibata's own artwork",
        []() { for (int i = 0; i < 4; i++) if (kCursorSizes[i] == g_set.cursorSize) return i; return 0; },
        [](int v) { if (v >= 0 && v < 4) { g_set.cursorSize = kCursorSizes[v]; ThemeApplyCursors(); ApplyLive(); } },
        {L"Small", L"Medium", L"Large", L"Huge"}});
    pages.push_back(ap);

    // -------- Menu Bar
    Page mb; mb.name = L"Panel"; mb.glyph = L"\xE737";
    mb.rows.push_back({C_SWITCH, L"Show the panel", L"The macOS-style menu bar at the top",
        []() { return g_set.menubar; }, [](int v) { g_set.menubar = v; MenuBarStop(); if (v) MenuBarStart(); ApplyLive(); }});
    mb.rows.push_back({C_SEG, L"Glass style", L"Also for the Dock and Notification Center; the sliders below fine-tune it",
        []() { return g_set.glassPreset; }, [](int v) {
            g_set.glassPreset = v;
            if (v == 0) { g_set.panelGlass = 20; g_set.panelTint = 0; }
            else if (v == 1) { g_set.panelGlass = 45; g_set.panelTint = 15; }
            else if (v == 2) { g_set.panelGlass = 72; g_set.panelTint = 55; }
            MenuBarRetint(); ApplyLive();
        }, {L"Clear", L"Balanced", L"Tinted", L"Solid"}});
    mb.rows.push_back({C_COLOR, L"Solid colour", L"For Solid. Kept dark enough (light enough in light mode) for the text. First: grey; second: your accent colour",
        []() { return (int)g_set.solidColor; }, [](int v) { g_set.solidColor = (unsigned)v; g_set.glassPreset = 3; MenuBarRetint(); ApplyLive(); }});
    mb.rows.back().colors = {kColorAuto, kColorAccent, 0x3478F6, 0x30D158, 0xFF9F0A, 0xFF375F, 0xBF5AF2, 0x64D2FF};
    mb.rows.push_back({C_SLIDER, L"Opacity", L"Lower is clearer; higher is more solid",
        []() { return g_set.panelGlass; }, [](int v) { g_set.panelGlass = v; LeaveSolid(); MenuBarRetint(); ApplyLive(); }, {}, 0, 100});
    mb.rows.back().unit = L"%";
    mb.rows.back().stops = {0, 25, 50, 75, 100};
    mb.rows.back().preview = [](int v) { g_set.panelGlass = v; LeaveSolid(); MenuBarRetint(); };
    mb.rows.push_back({C_SLIDER, L"Tint", L"How much the glass takes on your accent colour",
        []() { return g_set.panelTint; }, [](int v) { g_set.panelTint = v; LeaveSolid(); MenuBarRetint(); ApplyLive(); }, {}, 0, 100});
    mb.rows.back().unit = L"%";
    mb.rows.back().stops = {0, 25, 50, 75, 100};
    mb.rows.back().preview = [](int v) { g_set.panelTint = v; LeaveSolid(); MenuBarRetint(); };
    mb.rows.push_back({C_HEADER, L"Size and shape"});
    mb.rows.push_back({C_SLIDER, L"Height", L"Thickness of the panel",
        []() { return g_set.panelHeight; }, [](int v) { g_set.panelHeight = v; MenuBarRelayout(); ApplyLive(); }, {}, 22, 56});
    mb.rows.back().unit = L" px";   // resizes every maximized window too: applied on release
    mb.rows.back().stops = {22, 28, 36, 46, 56};
    mb.rows.push_back({C_SLIDER, L"Gap", L"One gap for the panel, the Dock and windows, so the space matches all around; 0 attaches them to the screen edges",
        []() { return g_set.gap; }, [](int v) { g_set.gap = v; GapApply(); ApplyLive(); }, {}, 0, 24});
    mb.rows.back().unit = L" px";   // moves the Dock and maximized windows too: applied on release
    mb.rows.back().stops = {0, 6, 12, 18, 24};
    mb.rows.back().step = 2;
    mb.rows.push_back({C_SLIDER, L"Roundness", L"0 is square, 100 a full pill. Round glass is see-through but not blurred",
        []() { return g_set.panelRound; }, [](int v) { g_set.panelRound = v; MenuBarReshape(); ApplyLive(); }, {}, 0, 100});
    mb.rows.back().unit = L"%";
    mb.rows.back().stops = {0, 25, 50, 75, 100};
    mb.rows.back().preview = [](int v) { g_set.panelRound = v; MenuBarReshape(); };
    mb.rows.push_back({C_SLIDER, L"Spacing", L"Between the items on the panel",
        []() { return g_set.panelSpacing; }, [](int v) { g_set.panelSpacing = v; MenuBarReshape(); ApplyLive(); }, {}, 8, 32});
    mb.rows.back().unit = L" px";
    mb.rows.back().stops = {8, 16, 24, 32};
    mb.rows.back().step = 2;
    mb.rows.back().preview = [](int v) { g_set.panelSpacing = v; MenuBarReshape(); };
    mb.rows.push_back({C_SLIDER, L"Text and icon size", L"",
        []() { return g_set.panelText; }, [](int v) { g_set.panelText = v; MenuBarReshape(); ApplyLive(); }, {}, 80, 140});
    mb.rows.back().unit = L"%";
    mb.rows.back().stops = {80, 100, 120, 140};
    mb.rows.back().preview = [](int v) { g_set.panelText = v; MenuBarReshape(); };
    mb.rows.push_back({C_BUTTON, L"Reset size and shape", L"", nullptr, nullptr, {}, 0, 100, []() {
        Settings d;
        g_set.panelHeight = d.panelHeight; g_set.panelRound = d.panelRound;
        g_set.panelSpacing = d.panelSpacing; g_set.panelText = d.panelText;
        MenuBarRelayout(); ApplyLive();   // the gap is shared with the Dock and windows: left as it is
    }});
    mb.rows.push_back({C_HEADER, L"Notification Center"});
    mb.rows.push_back({C_SLIDER, L"Roundness", L"Corners of Notification Center; its cards follow",
        []() { return g_set.ncRound; }, [](int v) { g_set.ncRound = v; ApplyLive(); }, {}, 0, 24});
    mb.rows.back().unit = L" px";
    mb.rows.back().stops = {0, 6, 12, 18, 24};
    mb.rows.back().step = 2;
    mb.rows.push_back({C_HEADER, L"Clock"});
    mb.rows.push_back({C_SWITCH, L"24-hour clock", L"",
        []() { return g_set.clock24; }, [](int v) { g_set.clock24 = v; MenuBarRefresh(); ApplyLive(); }});
    mb.rows.push_back({C_SWITCH, L"Show the date", L"",
        []() { return g_set.clockDate; }, [](int v) { g_set.clockDate = v; MenuBarRefresh(); ApplyLive(); }});
    mb.rows.push_back({C_SWITCH, L"Show seconds", L"",
        []() { return g_set.clockSeconds; }, [](int v) { g_set.clockSeconds = v; ApplyLive(); }});
    mb.rows.push_back({C_SWITCH, L"Centre the clock", L"Off: the clock sits on the right. The calendar drops from the clock either way",
        []() { return g_set.clockCenter; }, [](int v) { g_set.clockCenter = v; MenuBarRefresh(); ApplyLive(); }});
    mb.rows.push_back({C_SWITCH, L"Battery percentage", L"",
        []() { return g_set.showBattery; }, [](int v) { g_set.showBattery = v; MenuBarRefresh(); ApplyLive(); }});
    pages.push_back(mb);

    // -------- Dock
    Page dk; dk.name = L"Dock"; dk.glyph = L"\xE90E";
    dk.rows.push_back({C_SWITCH, L"Show the Dock", L"",
        []() { return g_set.dock; }, [](int v) { g_set.dock = v; DockStop(); if (v) DockStart(); ApplyLive(); }});
    dk.rows.push_back({C_SLIDER, L"Icon size", L"",
        []() { return g_set.dockSize; }, [](int v) { g_set.dockSize = v; g_set.dockMagnifySize = std::max(g_set.dockMagnifySize, v + 10); DockStop(); DockStart(); ApplyLive(); }, {}, 32, 84});
    dk.rows.back().unit = L" px";   // restarting the Dock per pixel lagged: applied on release
    dk.rows.back().stops = {32, 44, 52, 64, 76, 84};
    dk.rows.push_back({C_SLIDER, L"Roundness", L"0 is square, 100 a full pill",
        []() { return g_set.dockRound; }, [](int v) { g_set.dockRound = v; DockRefresh(); ApplyLive(); }, {}, 0, 100});
    dk.rows.back().unit = L"%";
    dk.rows.back().stops = {0, 25, 50, 75, 100};
    dk.rows.back().preview = [](int v) { g_set.dockRound = v; DockRefresh(); };
    dk.rows.push_back({C_SLIDER, L"Gap", L"One gap for the panel, the Dock and windows, so the space matches all around; 0 attaches them to the screen edges",
        []() { return g_set.gap; }, [](int v) { g_set.gap = v; GapApply(); ApplyLive(); }, {}, 0, 24});
    dk.rows.back().unit = L" px";
    dk.rows.back().stops = {0, 6, 12, 18, 24};
    dk.rows.back().step = 2;
    dk.rows.push_back({C_SLIDER, L"Spacing", L"Between the icons",
        []() { return g_set.dockSpacing; }, [](int v) { g_set.dockSpacing = v; DockRefresh(); ApplyLive(); }, {}, 0, 20});
    dk.rows.back().unit = L" px";
    dk.rows.back().stops = {0, 4, 8, 12, 16, 20};
    dk.rows.back().step = 2;
    dk.rows.back().preview = [](int v) { g_set.dockSpacing = v; DockRefresh(); };
    dk.rows.push_back({C_COLOR, L"Running dot colour", L"The dot under open apps. First: automatic grey; second: your accent colour",
        []() { return (int)g_set.dockDotColor; }, [](int v) { g_set.dockDotColor = (unsigned)v; DockRefresh(); ApplyLive(); }});
    dk.rows.back().colors = {kColorAuto, kColorAccent, 0xFFFFFF, 0x3478F6, 0x30D158, 0xFF9F0A, 0xFF375F, 0xBF5AF2};
    dk.rows.push_back({C_SWITCH, L"Magnify on hover", L"",
        []() { return g_set.dockMagnify; }, [](int v) { g_set.dockMagnify = v; DockStop(); DockStart(); ApplyLive(); }});
    dk.rows.push_back({C_SEG, L"Hiding", L"Intellihide hides the Dock only when a window overlaps it; push the pointer to the bottom edge to show it",
        []() { return g_set.dockHide; }, [](int v) { g_set.dockHide = v; DockStop(); DockStart(); ApplyLive(); },
        {L"Off", L"Intellihide", L"Auto-hide"}});
    dk.rows.push_back({C_SEG, L"App icons", L"Original shows each app's own icon, like the taskbar; macOS style uses the bundled replacement set",
        []() { return g_set.iconStyle; }, [](int v) { g_set.iconStyle = v; DockStop(); DockStart(); ApplyLive(); },
        {L"Original", L"macOS style"}});
    dk.rows.push_back({C_SEG, L"Downloads stack", L"Fan arcs your newest files up out of the Dock; Automatic switches to a grid when there are many",
        []() { return g_set.dlStyle; }, [](int v) { g_set.dlStyle = v; ApplyLive(); },
        {L"Fan", L"Grid", L"Automatic"}});
    pages.push_back(dk);

    // -------- Features
    Page ft; ft.name = L"Features"; ft.glyph = L"\xEA86";
    ft.rows.push_back({C_SWITCH, L"Mission Control", L"Top-left hot corner, or Ctrl+Up, shows all windows",
        []() { return g_set.missionControl; }, [](int v) { g_set.missionControl = v; ApplyLive(); }});
    ft.rows.push_back({C_SWITCH, L"Hot corner", L"Push into the top-left corner for Mission Control",
        []() { return g_set.hotCorner; }, [](int v) { g_set.hotCorner = v; ApplyLive(); }});
    ft.rows.push_back({C_SWITCH, L"Cover-flow Alt+Tab", L"Replace the Windows switcher",
        []() { return g_set.switcher; }, [](int v) { g_set.switcher = v; ApplyLive(); }});
    ft.rows.push_back({C_SWITCH, L"Launchpad", L"A full-screen grid of all apps (Ctrl+Space, or F4)",
        []() { return g_set.launchpad; }, [](int v) { g_set.launchpad = v; ApplyLive(); }});
    ft.rows.push_back({C_SWITCH, L"Spotlight search", L"Tap the Windows key to search; Win+A opens the Start menu",
        []() { return g_set.spotlight; }, [](int v) { g_set.spotlight = v; ApplyLive(); }});
    ft.rows.push_back({C_SWITCH, L"Clipboard history", L"In the menu bar",
        []() { return g_set.clipboard; }, [](int v) { g_set.clipboard = v; ClipboardStop(); if (v) ClipboardStart(); MenuBarRefresh(); ApplyLive(); }});
    ft.rows.push_back({C_SWITCH, L"Shake to find the pointer", L"Shake the mouse and the pointer grows; keep shaking to make it bigger",
        []() { return g_set.shakeFind; }, [](int v) { g_set.shakeFind = v; ApplyLive(); }});
    ft.rows.push_back({C_SWITCH, L"Caffeine", L"Keep the screen awake",
        []() { return g_set.caffeine; }, [](int v) { g_set.caffeine = v; CaffeineSet(v); MenuBarRefresh(); ApplyLive(); }});
    pages.push_back(ft);

    // -------- Windows
    Page wn; wn.name = L"Windows"; wn.glyph = L"\xE7F4";
    wn.rows.push_back({C_SEG, L"Windows taskbar", L"Hidden gives the most macOS-like desktop",
        []() { return g_set.taskbar; }, [](int v) { g_set.taskbar = v; TaskbarApply(); ApplyLive(); },
        {L"Shown", L"Auto-hide", L"Hidden"}});
    wn.rows.push_back({C_SWITCH, L"Gap around windows", L"Keep maximized windows one gap from the panel, the Dock and the screen edges. The gap is set on the Panel and Dock pages",
        []() { return (int)g_set.gapWindows; }, [](int v) { g_set.gapWindows = v != 0; GapApply(); ApplyLive(); }});
    wn.rows.push_back({C_SEG, L"Window corners", L"For app windows. Default is how Windows draws them",
        []() { return g_set.windowCorners; }, [](int v) { g_set.windowCorners = v; WindowCornersApply(); ApplyLive(); },
        {L"Default", L"Square", L"Small", L"Round"}});
    wn.rows.push_back({C_SWITCH, L"Keep maximized windows round", L"With Small or Round. Windows draws maximized windows square, so they fill the space instead. Maximize again to go back to the size before",
        []() { return (int)g_set.fillMaximized; }, [](int v) { g_set.fillMaximized = v != 0; WindowCornersApply(); ApplyLive(); }});
    wn.rows.push_back({C_SWITCH, L"Start Golden Gate at login", L"",
        []() { return g_set.startAtLogin; }, [](int v) { g_set.startAtLogin = v; SaveSettings(); }});
    wn.rows.push_back({C_HEADER, L"About"});
    wn.rows.push_back({C_BUTTON, L"About Golden Gate", L"Version, licences and credits", nullptr, nullptr, {}, 0, 100, []() { ShowAbout(); }});
    wn.rows.push_back({C_BUTTON, L"Restart Golden Gate", L"If the panel or the Dock isn't showing properly", nullptr, nullptr, {}, 0, 100, []() { RestartApp(); }});
    wn.rows.push_back({C_BUTTON, L"Restore Windows look", L"Undo every change Golden Gate made", nullptr, nullptr, {}, 0, 100,
        []() { ShowConfirm(L"Restore Windows", L"Put the cursor, colours, wallpaper and taskbar back the way Windows had them? Golden Gate keeps running.", L"Restore",
            []() { ThemeRestoreAll(); TaskbarRestore(); }); }});
    pages.push_back(wn);
}

// every option as wide as the longest one needs
static float SegW(const Row &row) {
    float w = 72;
    for (auto &o : row.options) w = std::max(w, TextWidth(o, 12, DWRITE_FONT_WEIGHT_SEMI_BOLD) + 22);
    return w;
}

void SettingsWin::OnPaint() {
    float w = W(), h = H();
    // opaque base: with the standard frame there's no glass behind the content
    Fill(D2D1::RectF(0, 0, w, h), WithAlpha(g_pal.panelStrong, 1.f), 0);
    // sidebar
    Fill(D2D1::RectF(0, 0, sidebarW, h), g_pal.panel, 0);
    Line(sidebarW, 0, sidebarW, h, g_pal.separator);
    // the window buttons are Windows' own, in the standard title bar above
    Text(L"Golden Gate", D2D1::RectF(18, 14, sidebarW - 10, 40), g_pal.text, 15, DWRITE_FONT_WEIGHT_BOLD);
    float y = kNavTop;
    for (int i = 0; i < (int)pages.size(); i++) {
        D2D1_RECT_F r = D2D1::RectF(10, y, sidebarW - 10, y + 36);
        if (i == page) Pill(r, g_pal.accent);
        D2D1_COLOR_F fg = i == page ? g_pal.accentText : g_pal.text;
        Text(pages[i].glyph, D2D1::RectF(24, y, 48, y + 36), fg, 14, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, true);
        Text(pages[i].name, D2D1::RectF(52, y, sidebarW - 14, y + 36), fg, 13.5f, DWRITE_FONT_WEIGHT_MEDIUM);
        y += 40;
    }
    // page content
    float cx = sidebarW + 28, cw = w - sidebarW - 56;
    y = 28 - scroll;
    Text(pages[page].name, D2D1::RectF(cx, y, w - 20, y + 36), g_pal.text, 22, DWRITE_FONT_WEIGHT_BOLD);
    y += 52;
    auto &rows = pages[page].rows;
    for (int i = 0; i < (int)rows.size(); i++) {
        Row &row = rows[i];
        if (row.type == C_HEADER) {
            Text(row.label, D2D1::RectF(cx, y + 10, w - 20, y + 34), g_pal.textFaint, 12, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            y += 40;
            continue;
        }
        // the control's width first, so the label and description use only the
        // space to its left (wider controls used to sit on top of the text), and
        // the row grows when a long description wraps instead of clipping it
        float ctlR = cx + cw - 16;
        float ctlW = 0;
        switch (row.type) {
        case C_SWITCH: ctlW = 56; break;
        case C_SEG:    ctlW = SegW(row) * row.options.size(); break;
        case C_SLIDER: ctlW = 200 + 56; break;   // value label + track
        case C_CHOICE: ctlW = 180; break;
        case C_BUTTON: ctlW = TextWidth(row.label, 13, DWRITE_FONT_WEIGHT_MEDIUM) + 32; break;   // says it all itself
        case C_COLOR:  ctlW = (24 + 8) * (float)SwatchesOf(row).size() - 8; break;
        default: break;
        }
        float textL = cx + 16, textR = ctlW > 0 ? ctlR - ctlW - 20 : ctlR;
        float subH = row.sub.empty() ? 0 : TextHeight(row.sub, 11.5f, textR - textL);
        float rh = row.sub.empty() ? 52 : std::max(60.f, 30 + subH + 14);
        row.rect = D2D1::RectF(cx, y, cx + cw, y + rh);
        Fill(D2D1::RectF(cx, y, cx + cw, y + rh - 6), g_pal.panel, 18);
        if (row.type != C_BUTTON) Text(row.label, D2D1::RectF(textL, y + (row.sub.empty() ? 0 : 8), textR, y + (row.sub.empty() ? rh - 6 : 30)),
             g_pal.text, 13.5f, DWRITE_FONT_WEIGHT_MEDIUM);
        if (!row.sub.empty())
            {
            float sy = row.type == C_BUTTON ? y + (rh - 6 - subH) / 2 : y + 30;
            TextWrap(row.sub, D2D1::RectF(textL, sy, textR, sy + subH + 2), g_pal.textDim, 11.5f);
        }
        // control on the right
        if (row.type == C_SWITCH) {
            bool on = row.get() != 0;
            // a wide capsule with a pill for a knob. Flipping it slides the knob across,
            // swollen and see-through like a drop of glass on the way
            float sw = 56, sh = 26, sx = ctlR - sw, sy = y + (rh - 6 - sh) / 2, kw = 34, kh = 20, in = 3;
            float p = on ? 1.f : 0.f, glass = 0;
            if (flipRow == &row) {
                float t = std::min(1.f, (GetTickCount64() - flipStart) / FLIP_MS);
                float e = 1 - (1 - t) * (1 - t) * (1 - t);
                p = on ? e : 1 - e;
                glass = sinf(t * 3.14159265f);
            }
            D2D1_RECT_F tr = D2D1::RectF(sx, sy, sx + sw, sy + sh);
            Pill(tr, g_pal.dark ? Rgb(0xFFFFFF, 0.16f) : Rgb(0x000000, 0.12f));
            Pill(tr, WithAlpha(g_pal.accent, g_pal.accent.a * p));
            float kx = sx + in + (sw - in * 2 - kw) * p, grow = 3 * glass;
            D2D1_RECT_F k = D2D1::RectF(kx - grow, sy + in - grow, kx + kw + grow, sy + in + kh + grow);
            Pill(D2D1::RectF(k.left - 0.5f, k.top + 0.5f, k.right + 0.5f, k.bottom + 1.5f), Rgb(0x000000, 0.14f));
            Pill(k, Rgb(0xFFFFFF, 1 - 0.45f * glass));
            if (glass > 0) Stroke(k, Rgb(0xFFFFFF, 0.9f * glass), (k.bottom - k.top) / 2, 1);
            row.ctlRect = D2D1::RectF(sx, sy, sx + sw, sy + sh);
        } else if (row.type == C_SEG) {
            float segW = SegW(row), totW = segW * row.options.size(), sx = ctlR - totW, sy = y + (rh - 6 - 28) / 2;
            Pill(D2D1::RectF(sx, sy, sx + totW, sy + 28), g_pal.hover);
            int cur = row.get();
            for (int o = 0; o < (int)row.options.size(); o++) {
                D2D1_RECT_F sr = D2D1::RectF(sx + o * segW, sy, sx + (o + 1) * segW, sy + 28);
                if (o == cur) Pill(D2D1::RectF(sr.left + 2, sr.top + 2, sr.right - 2, sr.bottom - 2), g_pal.panelStrong);
                Text(row.options[o], sr, g_pal.text, 12, o == cur ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            row.ctlRect = D2D1::RectF(sx, sy, sx + totW, sy + 28);
        } else if (row.type == C_SLIDER) {
            // track with labelled stops underneath; the current value on the left
            float sw = 200, sx = ctlR - sw, sy = y + (rh - 6) / 2 - (row.stops.empty() ? 0 : 7);
            bool dragging = (&row == dragRow);
            int val = dragging ? dragVal : row.get();
            float span = (float)std::max(1, row.max - row.min);
            auto xOf = [&](int v) { return sx + sw * std::max(0.f, std::min(1.f, (v - row.min) / span)); };
            float kx = xOf(val);
            Fill(D2D1::RectF(sx, sy - 3, sx + sw, sy + 3), g_pal.hover, 3);
            Fill(D2D1::RectF(sx, sy - 3, kx, sy + 3), g_pal.accent, 3);
            for (int s : row.stops) {
                float tx = xOf(s);
                bool on = (s == val);
                Circle(tx, sy, 2.f, s <= val ? WithAlpha(Rgb(0xFFFFFF), 0.8f) : g_pal.textFaint, true);
                wchar_t lb[16];
                swprintf(lb, 16, L"%d%ls", s, row.unit == L"%" ? L"%" : L"");
                Text(lb, D2D1::RectF(tx - 22, sy + 10, tx + 22, sy + 25), on ? g_pal.text : g_pal.textDim, 10.5f,
                     on ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            float kr = dragging ? 10.f : 9.f;
            Circle(kx, sy, kr, Rgb(0xFFFFFF), true);
            Circle(kx, sy, kr, g_pal.separator, false, 1);
            wchar_t vb[24];
            swprintf(vb, 24, L"%d%ls", val, row.unit.c_str());
            Text(vb, D2D1::RectF(sx - 56, sy - 10, sx - 16, sy + 10), g_pal.text, 12, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_TRAILING);
            row.ctlRect = D2D1::RectF(sx, sy - 12, sx + sw, sy + 12);
        } else if (row.type == C_CHOICE) {
            float cwid = 180, sx = ctlR - cwid, sy = y + (rh - 6 - 28) / 2;
            Pill(D2D1::RectF(sx, sy, sx + cwid, sy + 28), g_pal.hover);
            int cur = row.get();
            std::wstring val = (cur >= 0 && cur < (int)row.options.size()) ? row.options[cur] : L"";
            Text(val, D2D1::RectF(sx + 14, sy, sx + cwid - 28, sy + 28), g_pal.text, 12.5f);
            Text(L"", D2D1::RectF(sx, sy, sx + cwid - 12, sy + 28), g_pal.textDim, 11, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING, true);
            row.ctlRect = D2D1::RectF(sx, sy, sx + cwid, sy + 28);
        } else if (row.type == C_COLOR) {
            const auto &sw8 = SwatchesOf(row);
            int n = (int)sw8.size();
            float sw = 24, gap = 8, totW = (sw + gap) * n - gap, sx = ctlR - totW, sy = y + (rh - 6 - sw) / 2;
            unsigned cur = (unsigned)row.get() & 0xFFFFFF;
            for (int o = 0; o < n; o++) {
                float px = sx + o * (sw + gap), ccx = px + sw / 2, ccy = sy + sw / 2;
                unsigned v = sw8[o];
                D2D1_COLOR_F col = v == kColorAuto && !row.colors.empty() ? g_pal.textDim
                                 : v == kColorAccent && !row.colors.empty() ? g_pal.accent : Rgb(v);
                Circle(ccx, ccy, sw / 2, col, true);
                if (v == 0xFFFFFF) Circle(ccx, ccy, sw / 2, g_pal.separator, false, 1);   // white on a light page
                if (v == kColorAccent && !row.colors.empty()) Circle(ccx, ccy, sw / 2 - 4, Rgb(0xFFFFFF, 0.9f), false, 1.5f);
                if (cur == (v & 0xFFFFFF)) Circle(ccx, ccy, sw / 2 + 3, g_pal.text, false, 2);
            }
            row.ctlRect = D2D1::RectF(sx, sy, sx + totW, sy + sw);
        } else if (row.type == C_BUTTON) {
            float bw = ctlW, sx = ctlR - bw, sy = y + (rh - 6 - 30) / 2;
            Pill(D2D1::RectF(sx, sy, sx + bw, sy + 30), g_pal.hover);
            Text(row.label, D2D1::RectF(sx, sy, sx + bw, sy + 30), g_pal.text, 13, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
            row.ctlRect = D2D1::RectF(sx, sy, sx + bw, sy + 30);
            row.rect = D2D1::RectF(cx, y, cx + 10, y + 10);   // left label not clickable
        }
        y += rh;
    }
    // the window grew, or this page is shorter: don't stay scrolled past the end
    maxScroll = std::max(0.f, y + scroll + 22 - h);
    if (scroll > maxScroll) { scroll = maxScroll; Invalidate(); }
}

// Slider drag: the knob sticks to the nearest labelled stop and only moves on
// once the pointer passes halfway to the next (or moves in steps, see Row::step). While dragging only the cheap
// preview runs (if any); the full set() (save + apply) runs once on release.
void SettingsWin::SliderTo(float x) {
    Row &r = *dragRow;
    D2D1_RECT_F c = r.ctlRect;
    float f = std::max(0.f, std::min(1.f, (x - c.left) / std::max(1.f, c.right - c.left)));
    float raw = r.min + f * (r.max - r.min);
    int v = (int)lroundf(raw);
    if (r.step > 0) v = std::min(r.max, r.min + (int)lroundf((raw - r.min) / r.step) * r.step);
    else if (!r.stops.empty()) {
        v = r.stops[0];
        for (int s : r.stops) if (fabsf(s - raw) < fabsf(v - raw)) v = s;
    }
    if (v != dragVal) {
        dragVal = v;
        if (r.preview) r.preview(v);
        Invalidate();
    }
}
void SettingsWin::EndSliderDrag() {
    if (!dragRow) return;
    Row *r = dragRow;
    dragRow = nullptr;
    if (GetCapture() == hwnd) ReleaseCapture();
    if (dragVal != dragStart) r->set(dragVal);
    Invalidate();
}

void SettingsWin::OnMouse(UINT msg, float x, float y, WPARAM wp) {
    if (msg == WM_MOUSEWHEEL) {
        scroll = std::max(0.f, std::min(maxScroll, scroll - GET_WHEEL_DELTA_WPARAM(wp) / 3.f));
        Invalidate();
        return;
    }
    if (dragRow) {   // mouse is captured: follow it anywhere until release
        if (msg == WM_MOUSEMOVE || msg == WM_LBUTTONUP) SliderTo(x);
        if (msg == WM_LBUTTONUP) EndSliderDrag();
        return;
    }
    bool down = (msg == WM_LBUTTONDOWN);
    bool drag = (msg == WM_MOUSEMOVE && (wp & MK_LBUTTON));
    bool up = (msg == WM_LBUTTONUP);
    if (down && x < sidebarW && y >= kNavTop - 4) {
        int i = (int)((y - kNavTop) / 40);
        if (i >= 0 && i < (int)pages.size()) { page = i; scroll = 0; Invalidate(); }
        return;
    }
    auto &rows = pages[page].rows;
    for (auto &row : rows) {
        D2D1_RECT_F c = row.ctlRect;
        bool in = x >= c.left - 4 && x <= c.right + 4 && y >= c.top - 6 && y <= c.bottom + 6;
        if (!in) continue;
        if (row.type == C_SWITCH && up) { row.set(row.get() ? 0 : 1); Flip(&row); return; }
        if (row.type == C_SEG && up) {
            int o = (int)((x - c.left) / ((c.right - c.left) / row.options.size()));
            o = std::max(0, std::min((int)row.options.size() - 1, o));
            row.set(o); Invalidate(); return;
        }
        if (row.type == C_SLIDER && down) {
            dragRow = &row;
            dragVal = dragStart = row.get();
            SetCapture(hwnd);
            SliderTo(x);
            Invalidate(); return;
        }
        if (row.type == C_COLOR && up) {
            const auto &sw8 = SwatchesOf(row);
            float sw = 24, gap = 8;
            int o = (int)((x - c.left) / (sw + gap));
            if (o >= 0 && o < (int)sw8.size()) { row.set((int)sw8[o]); Invalidate(); }
            return;
        }
        if (row.type == C_CHOICE && up) {
            std::vector<MenuItem> m;
            int cur = row.get();
            for (int o = 0; o < (int)row.options.size(); o++) {
                MenuItem it;
                it.text = row.options[o];
                it.checked = (o == cur);
                int oo = o;
                Row *rp = &row;
                it.action = [rp, oo]() { rp->set(oo); if (g_settings) g_settings->Invalidate(); };
                m.push_back(it);
            }
            RECT wr; GetWindowRect(hwnd, &wr);
            PopupMenu(m, wr.left + (int)(c.left * scale), wr.top + (int)(c.bottom * scale), hwnd, (c.right - c.left) / 1);
            return;
        }
        if (row.type == C_BUTTON && up) { if (row.click) row.click(); return; }
    }
}

LRESULT SettingsWin::OnMessage(UINT m, WPARAM wp, LPARAM lp, bool &handled) {
    // Windows' own title bar: its close button hides Settings (it's reopened often
    // and keeps its state) instead of destroying the window under us
    if (m == WM_CLOSE) { Show(false); handled = true; return 0; }
    if (m == WM_TIMER && wp == FLIP_TIMER) {
        if (GetTickCount64() - flipStart >= FLIP_MS) { KillTimer(hwnd, FLIP_TIMER); flipRow = nullptr; }
        Invalidate();
        handled = true;
        return 0;
    }
    // capture taken away mid-drag (Alt+Tab, a popup): keep where the knob got to
    if (m == WM_CAPTURECHANGED && dragRow && (HWND)lp != hwnd) { EndSliderDrag(); handled = true; return 0; }
    if (m == WM_GETMINMAXINFO) {
        auto *mm = (MINMAXINFO *)lp;
        mm->ptMinTrackSize = {(LONG)(620 * scale), (LONG)(420 * scale)};
        handled = true;
        return 0;
    }
    handled = false;
    return 0;
}

void SettingsOpen() {
    if (g_settings) {
        // already open, maybe minimised: showing a minimised window leaves it minimised
        // (restore also brings back a maximised one maximised)
        if (IsIconic(g_settings->hwnd)) ShowWindow(g_settings->hwnd, SW_RESTORE);
        else g_settings->Show(true, false);
        ActivateWindow(g_settings->hwnd);   // brings it to the front
        return;
    }
    g_settings = new SettingsWin();
    HMONITOR mon = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    float sc = DpiScaleForMonitor(mon);
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfo(mon, &mi);
    int w = (int)(760 * sc), h = (int)(560 * sc);
    int cx = (mi.rcWork.left + mi.rcWork.right) / 2, cy = (mi.rcWork.top + mi.rcWork.bottom) / 2;
    RECT r = {cx - w / 2, cy - h / 2, cx + w / 2, cy + h / 2};
    g_settings->BuildPages();
    g_settings->Create(Surface::Glass, L"Golden Gate Settings", WS_EX_APPWINDOW, r, nullptr, true);
    // a standard Windows window: title bar with minimise / maximise / close,
    // resizable border, snap. Surfaces are borderless tool windows by default, so
    // swap the styles, then grow the window so the content keeps its size.
    HWND win = g_settings->hwnd;
    DWORD style = WS_OVERLAPPEDWINDOW;
    DWORD ex = (GetWindowLongW(win, GWL_EXSTYLE) & ~WS_EX_TOOLWINDOW) | WS_EX_APPWINDOW;
    SetWindowLongW(win, GWL_STYLE, style);
    SetWindowLongW(win, GWL_EXSTYLE, ex);
    MARGINS none = {0, 0, 0, 0};   // the frame stays Windows' own, not stretched glass
    DwmExtendFrameIntoClientArea(win, &none);
    RECT wr = r;
    AdjustWindowRectExForDpi(&wr, style, FALSE, ex, (UINT)(96 * sc));
    SetWindowPos(win, nullptr, wr.left, wr.top, wr.right - wr.left, wr.bottom - wr.top,
                 SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOACTIVATE);
    HICON ico = (HICON)LoadImageW(g_inst, MAKEINTRESOURCEW(1), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE);
    if (ico) { SendMessageW(win, WM_SETICON, ICON_BIG, (LPARAM)ico); SendMessageW(win, WM_SETICON, ICON_SMALL, (LPARAM)ico); }
    g_settings->Show(true, true);
    SetForegroundWindow(g_settings->hwnd);
}

// ----------------------------------------------------- confirm / about ----
struct Dialog : Surface {
    std::wstring title, body, ok;
    std::function<void()> onOk;
    bool isAbout = false;
    D2D1_RECT_F okR, cancelR;
    void OnPaint() override;
    void OnMouse(UINT msg, float x, float y, WPARAM) override;
    void OnKey(UINT vk) override { if (vk == VK_ESCAPE) Close(); if (vk == VK_RETURN) { auto f = onOk; Close(); if (f) f(); } }
    void OnActivate(bool a) override { if (!a) Close(); }
    // Close once. Hiding/destroying the focused window makes Windows send a
    // "deactivated" message straight back into OnActivate -> Close; without the
    // guard that deleted the dialog twice and crashed (Empty Trash, Restart...).
    bool closing = false;
    void Close() {
        if (closing) return;
        closing = true;
        Destroy();          // detaches us from the window first, so no re-entry
        delete this;
    }
};

void Dialog::OnPaint() {
    float w = W(), h = H();
    Fill(D2D1::RectF(0, 0, w, h), g_pal.panelStrong, 14);
    float y = 28;
    if (isAbout) {
        // logo
        float cx = w / 2, cy = 70;
        Circle(cx, cy, 34, g_pal.text, true);
        Circle(cx, cy, 26, g_pal.panelStrong, true);
        Circle(cx, cy, 18, g_pal.text, true);
        Text(L"Golden Gate", D2D1::RectF(0, 118, w, 148), g_pal.text, 20, DWRITE_FONT_WEIGHT_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        Text(L"macOS-style desktop for Windows 11", D2D1::RectF(0, 148, w, 170), g_pal.textDim, 12.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
        TextWrap(body, D2D1::RectF(28, 184, w - 28, h - 60), g_pal.textDim, 11.5f, true);
        float bw = 100, bx = (w - bw) / 2, by = h - 48;
        Pill(D2D1::RectF(bx, by, bx + bw, by + 32), g_pal.accent);
        Text(L"OK", D2D1::RectF(bx, by, bx + bw, by + 32), g_pal.accentText, 13, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
        okR = D2D1::RectF(bx, by, bx + bw, by + 32);
        return;
    }
    Text(title, D2D1::RectF(24, y, w - 24, y + 30), g_pal.text, 16, DWRITE_FONT_WEIGHT_BOLD);
    y += 40;
    TextWrap(body, D2D1::RectF(24, y, w - 24, h - 70), g_pal.textDim, 13);
    float bw = 110, by = h - 52;
    cancelR = D2D1::RectF(w - bw * 2 - 30, by, w - bw - 30, by + 34);
    okR = D2D1::RectF(w - bw - 20, by, w - 20, by + 34);
    Pill(cancelR, g_pal.hover);
    Text(L"Cancel", cancelR, g_pal.text, 13, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
    Pill(okR, g_pal.accent);
    Text(ok, okR, g_pal.accentText, 13, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
}

void Dialog::OnMouse(UINT msg, float x, float y, WPARAM) {
    if (msg != WM_LBUTTONUP) return;
    if (x >= okR.left && x <= okR.right && y >= okR.top && y <= okR.bottom) {
        auto f = onOk; Close(); if (f) f(); return;
    }
    if (!isAbout && x >= cancelR.left && x <= cancelR.right && y >= cancelR.top && y <= cancelR.bottom) { Close(); return; }
}

static void OpenDialog(const std::wstring &title, const std::wstring &body, const std::wstring &ok,
                       std::function<void()> onOk, bool about) {
    Dialog *d = new Dialog();
    d->title = title; d->body = body; d->ok = ok; d->onOk = onOk; d->isAbout = about;
    HMONITOR mon = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    float sc = DpiScaleForMonitor(mon);
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfo(mon, &mi);
    // tall enough for the whole text
    float bodyH = TextHeight(body, about ? 11.5f : 13.f, about ? 380 - 56 : 420 - 48);
    int w = (int)((about ? 380 : 420) * sc), h = (int)((about ? 184 + bodyH + 72 : std::max(170.f, 68 + bodyH + 78)) * sc);
    int cx = (mi.rcWork.left + mi.rcWork.right) / 2, cy = (mi.rcWork.top + mi.rcWork.bottom) / 2;
    RECT r = {cx - w / 2, cy - h / 2, cx + w / 2, cy + h / 2};
    d->Create(Surface::Glass, L"Golden Gate", WS_EX_TOPMOST | WS_EX_DLGMODALFRAME, r, nullptr, true);
    d->Show(true, true);
    SetForegroundWindow(d->hwnd);
}

void ShowConfirm(const std::wstring &title, const std::wstring &body, const std::wstring &okText, std::function<void()> ok) {
    OpenDialog(title, body, okText, ok, false);
}
void ShowAbout() {
    OpenDialog(L"About", L"Version 2.6.2\n\nA desktop layer that runs beside Windows. Nothing in Windows is patched.\n\nFree software under the GPL-3.0. Includes Bibata cursors and MacTahoe icons (GPL-3.0), code from KDE Plasma (GPL-2.0+) and the Inter font (OFL). Golden Gate is not affiliated with Apple.",
               L"OK", nullptr, true);
}
