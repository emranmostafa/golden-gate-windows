// The top menu bar: one per monitor, reserving space with the AppBar API.
// Left: logo menu, focused app name, that app's menus (real HMENU when the app
// exposes one, otherwise a standard set that drives the app with shortcuts).
// Centre: clock. Right: status items (Control Center, clipboard, battery,
// volume, network), each a small glyph with its own menu/flyout.
#include "common.h"
#include <powrprof.h>

static float BarH() { return (float)g_set.panelHeight; }   // logical height
// acrylic tint in ABGR: alpha from the opacity setting (panelGlass, 0 clearest
// .. 100 solid), and the colour blended from a neutral grey toward the accent
// by the tint setting (panelTint, 0 neutral .. 100 strongly accent-tinted).
static unsigned PanelTint() {
    if (g_set.glassPreset == 3) {   // Solid: the chosen colour, toned toward the theme so the text reads
        int base = g_pal.dark ? 0x1E : 0xF2;
        unsigned c = g_set.solidColor == 0 ? (unsigned)(base * 0x10101) : g_set.solidColor == 1 ? g_set.accent : g_set.solidColor;
        float t = g_pal.dark ? 0.45f : 0.30f;
        int R = base + (int)((int)((c >> 16) & 255) - base) * t, G = base + (int)((int)((c >> 8) & 255) - base) * t, B = base + (int)((int)(c & 255) - base) * t;
        return 0xFF000000u | ((unsigned)B << 16) | ((unsigned)G << 8) | (unsigned)R;
    }
    unsigned a = (unsigned)(0x18 + g_set.panelGlass * 0xB0 / 100);   // 24..200 alpha
    if (a > 0xE0) a = 0xE0;
    int baseV = g_pal.dark ? 0x14 : 0xF2;                 // neutral grey per channel
    int aR = (g_set.accent >> 16) & 0xFF, aG = (g_set.accent >> 8) & 0xFF, aB = g_set.accent & 0xFF;
    float t = g_set.panelTint / 100.f * 0.6f;             // accent influence, capped at 60%
    int R = baseV + (int)((aR - baseV) * t);
    int G = baseV + (int)((aG - baseV) * t);
    int B = baseV + (int)((aB - baseV) * t);
    unsigned rgb = ((unsigned)R << 16) | ((unsigned)G << 8) | (unsigned)B;   // 0xRRGGBB
    return (a << 24) | ((rgb & 0xFF) << 16) | (rgb & 0xFF00) | ((rgb >> 16) & 0xFF);
}

D2D1_COLOR_F GlassColor() {
    unsigned t = PanelTint();
    float a = (t >> 24) / 255.f;   // a little denser than the tint over Windows' acrylic, which adds its own
    return D2D1::ColorF((t & 255) / 255.f, ((t >> 8) & 255) / 255.f, ((t >> 16) & 255) / 255.f, a + (1 - a) * 0.35f);
}
D2D1_COLOR_F GlassRim() { return D2D1::ColorF(1, 1, 1, g_pal.dark ? 0.14f : 0.55f); }

struct AppMenuSpec { std::wstring title; std::vector<MenuItem> items; };

// standard menus for an app that doesn't give us its own; items drive the
// panel's window (the top app on that monitor) with the usual Windows shortcuts.
// It may not be the focused one, so it's brought forward before the keys go.
static std::vector<AppMenuSpec> StandardMenus(const std::wstring &appName, HWND target) {
    // keys are copied into a vector: a captured initializer_list doesn't own its array
    auto key = [target](std::initializer_list<WORD> k) {
        std::vector<WORD> keys(k);
        return [keys, target]() {
            if (target && IsWindow(target) && GetForegroundWindow() != target) SetForegroundWindow(target);
            if (keys.size() == 1) SendKeys({keys[0]});
            else if (keys.size() == 2) SendKeys({keys[0], keys[1]});
        };
    };
    std::vector<AppMenuSpec> r;
    r.push_back({L"File", {
        {L"New Window", L"Ctrl+N", key({VK_CONTROL, 'N'})},
        {L"New Tab", L"Ctrl+T", key({VK_CONTROL, 'T'})},
        {L"Open…", L"Ctrl+O", key({VK_CONTROL, 'O'})},
        MenuItem::Sep(),
        {L"Print…", L"Ctrl+P", key({VK_CONTROL, 'P'})},
        {L"Save", L"Ctrl+S", key({VK_CONTROL, 'S'})},
        MenuItem::Sep(),
        {L"Close Tab", L"Ctrl+W", key({VK_CONTROL, 'W'})},
        {L"Close Window", L"Alt+F4", key({VK_MENU, VK_F4})},
    }});
    r.push_back({L"Edit", {
        {L"Undo", L"Ctrl+Z", key({VK_CONTROL, 'Z'})},
        {L"Redo", L"Ctrl+Y", key({VK_CONTROL, 'Y'})},
        MenuItem::Sep(),
        {L"Cut", L"Ctrl+X", key({VK_CONTROL, 'X'})},
        {L"Copy", L"Ctrl+C", key({VK_CONTROL, 'C'})},
        {L"Paste", L"Ctrl+V", key({VK_CONTROL, 'V'})},
        {L"Select All", L"Ctrl+A", key({VK_CONTROL, 'A'})},
        MenuItem::Sep(),
        {L"Find…", L"Ctrl+F", key({VK_CONTROL, 'F'})},
    }});
    r.push_back({L"View", {
        {L"Zoom In", L"Ctrl++", key({VK_CONTROL, VK_OEM_PLUS})},
        {L"Zoom Out", L"Ctrl+-", key({VK_CONTROL, VK_OEM_MINUS})},
        {L"Actual Size", L"Ctrl+0", key({VK_CONTROL, '0'})},
        MenuItem::Sep(),
        {L"Full Screen", L"F11", key({VK_F11})},
    }});
    MenuItem minimize{L"Minimize", L"", [target]() { if (target && IsWindow(target)) ShowWindow(target, SW_MINIMIZE); }};
    MenuItem zoom{L"Zoom", L"", [target]() { if (target && IsWindow(target)) ShowWindow(target, IsZoomed(target) ? SW_RESTORE : SW_MAXIMIZE); }};
    r.push_back({L"Window", {minimize, zoom,
        MenuItem::Sep(),
        {L"Bring All to Front", L"", []() { MissionControlToggle(); }}}});
    return r;
}

// try to read the focused window's own top-level menu (classic Win32 apps)
static bool RealMenus(HWND h, std::vector<AppMenuSpec> &out) {
    HMENU bar = GetMenu(h);
    if (!bar) return false;
    int n = GetMenuItemCount(bar);
    if (n <= 0) return false;
    for (int i = 0; i < n; i++) {
        wchar_t buf[128] = {};
        MENUITEMINFOW mi = {sizeof(mi)};
        mi.fMask = MIIM_STRING | MIIM_SUBMENU | MIIM_STATE;
        mi.dwTypeData = buf;
        mi.cch = 128;
        if (!GetMenuItemInfoW(bar, i, TRUE, &mi)) continue;
        if (!buf[0]) continue;
        AppMenuSpec spec;
        spec.title = buf;
        // remove the & accelerators for display
        spec.title.erase(std::remove(spec.title.begin(), spec.title.end(), L'&'), spec.title.end());
        HMENU sub = mi.hSubMenu;
        if (sub) {
            int sn = GetMenuItemCount(sub);
            for (int j = 0; j < sn; j++) {
                wchar_t sb[160] = {};
                MENUITEMINFOW si = {sizeof(si)};
                si.fMask = MIIM_STRING | MIIM_STATE | MIIM_ID | MIIM_FTYPE;
                si.dwTypeData = sb;
                si.cch = 160;
                if (!GetMenuItemInfoW(sub, j, TRUE, &si)) continue;
                if (si.fType & MFT_SEPARATOR) { spec.items.push_back(MenuItem::Sep()); continue; }
                if (!sb[0]) continue;
                std::wstring label = sb, shortcut;
                size_t tab = label.find(L'\t');
                if (tab != std::wstring::npos) { shortcut = label.substr(tab + 1); label = label.substr(0, tab); }
                label.erase(std::remove(label.begin(), label.end(), L'&'), label.end());
                MenuItem it;
                it.text = label;
                it.shortcut = shortcut;
                it.disabled = (si.fState & (MFS_DISABLED | MFS_GRAYED)) != 0;
                it.checked = (si.fState & MFS_CHECKED) != 0;
                UINT id = si.wID;
                it.action = [h, id]() { PostMessageW(h, WM_COMMAND, id, 0); };
                spec.items.push_back(it);
            }
        }
        if (!spec.items.empty()) out.push_back(spec);
    }
    return !out.empty();
}

// ------------------------------------------------------------- the bar ----
struct Bar : Surface {
    HMONITOR mon;
    bool primary;
    // hit zones on the left (logo + app name + menu titles) and right (status)
    struct Zone { float x0, x1; int id; };
    std::vector<Zone> left, right;
    std::wstring appName = L"Finder";
    HWND target = nullptr;     // the app window this panel names (top one on its monitor)
    // dragging the panel moves that window, like dragging its title bar
    HWND dragWin = nullptr;
    bool dragging = false, wasZoomed = false;
    POINT pressPt = {}, grab = {};
    void DragWindowTo(POINT c);
    void EndWindowDrag(POINT c);
    std::vector<AppMenuSpec> menus;
    bool menusAreReal = false;
    int hot = -1;          // index into a flattened zone list (left first, then right)
    float clockW = 0;
    std::wstring clockText;
    float clockZoneX0 = 0, clockZoneX1 = 0;

    void OnPaint() override;
    void OnMouse(UINT msg, float x, float y, WPARAM) override;
    void OnMouseLeave() override { if (hot != -1) { hot = -1; Invalidate(); } }
    LRESULT OnMessage(UINT msg, WPARAM wp, LPARAM lp, bool &handled) override;
    ULONGLONG lastFix = 0;   // throttle for the work-area watchdog
    RECT resv = {};          // the strip last reserved (SETPOS only when it changes)
    RECT placed = {};        // where the panel belongs
    bool fsHidden = false;   // hidden because a full-screen app is on this monitor
    void Rebuild();
    // the mark under the pointer: a pill around text, a circle around an icon
    float HoverH() { return std::min(H() - 4, 26 * std::max(1.f, g_set.panelText / 100.f)); }
    void HoverDot(float cx) { Circle(cx, H() / 2, HoverH() / 2, g_pal.hover); }
    void Hover(float x0, float x1) {
        float ph = HoverH(), cx = (x0 + x1) / 2, half = std::max(x1 - x0 + 4, ph) / 2;
        Pill(D2D1::RectF(cx - half, (H() - ph) / 2, cx + half, (H() + ph) / 2), g_pal.hover);
    }
    float Radius() { return H() / 2 * g_set.panelRound / 100.f; }
    void OpenLogoMenu(float x);
    void OpenAppMenu(int i, float x);
    void OpenStatusMenu(int id, float x);
    std::wstring Clock();
    int BatteryPercent(bool &charging);
    float right_x0_for(int id);
    RECT anchorAt(float x);
};

static std::vector<Bar *> g_bars;
static UINT_PTR g_timer = 0;
static int g_vol = 100, g_net = 1;   // what the volume and network icons show

std::wstring Bar::Clock() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t buf[128];
    const wchar_t *days[] = {L"Sun", L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat"};
    const wchar_t *mon3[] = {L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun", L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"};
    std::wstring s;
    if (g_set.clockDate) {
        wchar_t d[64];
        swprintf(d, 64, L"%ls %d %ls  ", days[st.wDayOfWeek], st.wDay, mon3[st.wMonth - 1]);
        s += d;
    }
    int h = st.wHour;
    const wchar_t *ap = L"";
    if (!g_set.clock24) { ap = h < 12 ? L" AM" : L" PM"; h = h % 12; if (h == 0) h = 12; }
    if (g_set.clockSeconds) swprintf(buf, 128, L"%d:%02d:%02d%ls", h, st.wMinute, st.wSecond, ap);
    else swprintf(buf, 128, L"%d:%02d%ls", h, st.wMinute, ap);
    return s + buf;
}

int Bar::BatteryPercent(bool &charging) {
    SYSTEM_POWER_STATUS ps;
    if (GetSystemPowerStatus(&ps) && ps.BatteryLifePercent <= 100) {
        charging = (ps.ACLineStatus == 1);
        return ps.BatteryLifePercent;
    }
    charging = false;
    return -1;
}

// The app each monitor's panel names: the focused window if it's on that monitor,
// otherwise the topmost app window there (EnumWindows walks top to bottom).
static HWND TopAppWindowOn(HMONITOR mon) {
    HWND fg = GetForegroundWindow();
    if (fg && IsAppWindow(fg) && !IsIconic(fg) && MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST) == mon) return fg;
    struct Scan { HMONITOR mon; HWND hit; } s = {mon, nullptr};
    EnumWindows([](HWND h, LPARAM lp) -> BOOL {
        auto *s = (Scan *)lp;
        if (IsIconic(h) || !IsAppWindow(h)) return TRUE;
        if (MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST) != s->mon) return TRUE;
        s->hit = h;
        return FALSE;
    }, (LPARAM)&s);
    return s.hit;
}

void Bar::Rebuild() {
    target = TopAppWindowOn(mon);
    menus.clear();
    menusAreReal = false;
    if (target) {
        appName = AppNameFor(target);
        std::vector<AppMenuSpec> real;
        if (RealMenus(target, real)) { menus = real; menusAreReal = true; }
        else menus = StandardMenus(appName, target);
    } else {
        appName = L"Desktop";
        menus = StandardMenus(appName, nullptr);
    }
    Invalidate();
}

// catch changes no event told us about (a window closed in the background, etc.):
// rebuild only the panels whose top window actually changed
void MenuBarTrack() {
    for (auto *b : g_bars)
        if (TopAppWindowOn(b->mon) != b->target) b->Rebuild();
}

void Bar::OnPaint() {
    float h = H();
    // the bar itself is the acrylic backdrop; a faint hairline under it
    // (around it, once it has round corners or stands clear of the screen edges)
    const float rad = Radius();
    const float top = g_set.panelGap > 0 ? 0 : -rad * 2;   // attached to the top edge: only the lower corners are round
    if (kind == Layered) {   // draws its own glass, like the Dock
        Fill(D2D1::RectF(0, top, W(), h), GlassColor(), rad);
        Stroke(D2D1::RectF(0.5f, top + 0.5f, W() - 0.5f, h - 0.5f), GlassRim(), std::max(0.f, rad - 0.5f), 1);
    } else if (g_set.panelGap > 0) Stroke(D2D1::RectF(0.5f, 0.5f, W() - 0.5f, h - 0.5f), g_pal.separator, 0, 1);
    else Line(0, h - 0.5f, W(), h - 0.5f, g_pal.separator);
    const float sp = (float)g_set.panelSpacing, pad = std::min(6.f, sp / 2), k = g_set.panelText / 100.f;
    const float edge = rad * 0.45f;   // keep the end items clear of round ends
    left.clear();
    right.clear();
    int zi = 0;
    float x = 8 + edge;
    // logo
    float logoW = 16 * k + sp - 2;
    {
        bool on = hot == zi;
        if (on) HoverDot(x + 8 * k);
        IWICBitmapSource *logo = ThemedIcon(L"..\\GoldenGate");   // not used; draw vector instead
        (void)logo;
        // draw the circle-in-ring mark
        float cy = h / 2, r = 8 * k, cx = x + r;
        Circle(cx, cy, r, g_pal.text, true);
        Circle(cx, cy, r * 0.78f, g_pal.panelStrong, true);
        Circle(cx, cy, r * 0.56f, g_pal.text, true);
        left.push_back({x - pad, x + 16 * k + pad - 1, zi++});
        x += logoW;
    }
    // app name (bold)
    {
        bool on = hot == zi;
        float tw = TextWidth(appName, 13.5f * k, DWRITE_FONT_WEIGHT_BOLD);
        if (on) Hover(x - pad, x + tw + pad);
        Text(appName, D2D1::RectF(x, 0, x + tw + 4, h), g_pal.text, 13.5f * k, DWRITE_FONT_WEIGHT_BOLD);
        left.push_back({x - pad, x + tw + pad, zi++});
        x += tw + sp;
    }
    // app menu titles
    for (size_t i = 0; i < menus.size(); i++) {
        bool on = hot == zi;
        float tw = TextWidth(menus[i].title, 13 * k, DWRITE_FONT_WEIGHT_NORMAL);
        if (on) Hover(x - pad, x + tw + pad);
        Text(menus[i].title, D2D1::RectF(x, 0, x + tw + 4, h), g_pal.text, 13 * k);
        left.push_back({x - pad, x + tw + pad, zi++});
        x += tw + sp;
    }
    // ---- clock (far right, like macOS) unless centred
    clockText = Clock();
    float cw = TextWidth(clockText, 12.5f * k, DWRITE_FONT_WEIGHT_MEDIUM);
    float rx = W() - 12 - edge;
    if (!g_set.clockCenter) {
        float cx0 = rx - cw;
        bool chot = hot == 200;
        if (chot) Hover(cx0 - pad, rx + pad);
        Text(clockText, D2D1::RectF(cx0, 0, rx + 2, h), g_pal.text, 12.5f * k, DWRITE_FONT_WEIGHT_MEDIUM);
        clockZoneX0 = cx0 - pad; clockZoneX1 = rx + pad;
        rx = cx0 - sp;
    }
    // status items, right-to-left: Control Center, Spotlight, battery, volume, Wi-Fi, clipboard, caffeine
    // every icon has the same size, whatever its share of the font's box, and a
    // round mark; pixel-aligned centres keep the circles even
    const float isz = std::min(15 * k, HoverH() - 5);
    auto addIcon = [&](wchar_t glyph, int id, wchar_t ref = 0) {
        float cx = floorf((rx - isz / 2) * scale + 0.5f) / scale;
        if (hot == id) HoverDot(cx);
        if (ref && ref != glyph) Icon(ref, cx, h / 2, isz, WithAlpha(g_pal.text, 0.3f));   // the whole symbol, faint, behind the lit part
        Icon(glyph, cx, h / 2, isz, g_pal.text, ref);
        right.push_back({cx - (isz + sp) / 2, cx + (isz + sp) / 2, id});
        rx = cx - isz / 2 - sp;
    };
    addIcon(0xE9E9, 100);        // Control Center
    if (g_set.spotlight) addIcon(0xE721, 106);   // Spotlight
    bool charging = false;
    int bat = g_set.showBattery ? BatteryPercent(charging) : -1;
    if (bat >= 0) {
        // the battery itself, filled to its level (with a bolt while charging), then
        // the number; one item, so one pill around both
        int lv = std::min(10, (bat + 5) / 10);
        wchar_t g = (wchar_t)(charging ? (lv == 10 ? 0xEA93 : lv == 9 ? 0xE83E : 0xE85A + lv) : (lv == 10 ? 0xE83F : 0xE850 + lv));
        wchar_t b[32];
        swprintf(b, 32, L"%d%%", bat);
        float tw = TextWidth(b, 12.5f * k, DWRITE_FONT_WEIGHT_MEDIUM), bw = 20 * k, x0 = rx - tw - 5 * k - bw;
        if (hot == 103) Hover(x0 - pad, rx + pad);
        Icon(g, x0 + bw / 2, h / 2, bw, g_pal.text);
        Text(b, D2D1::RectF(rx - tw, 0, rx + 1, h), g_pal.text, 12.5f * k, DWRITE_FONT_WEIGHT_MEDIUM);
        right.push_back({x0 - sp / 2, rx + sp / 2, 103});
        rx = x0 - sp;
    }
    // louder lights more of the speaker's waves; crossed out when muted
    if (g_vol < 0) addIcon(0xE74F, 104);
    else addIcon(g_vol == 0 ? 0xE992 : g_vol < 34 ? 0xE993 : g_vol < 67 ? 0xE994 : 0xE995, 104, 0xE995);
    addIcon(g_net == 2 ? 0xE839 : g_net ? 0xE701 : 0xF384, 105);      // Wi-Fi, a cable, or offline
    if (g_set.clipboard) addIcon(0xF0E3, 101);
    if (g_set.caffeine) addIcon(0xEC32, 102);

    // ---- centred clock sits between the app menus and the status items
    if (g_set.clockCenter) {
        float cx = (W() - cw) / 2;
        if (cx < x + 10) cx = x + 10;
        if (cx + cw > rx - 10) cx = rx - 10 - cw;
        bool chot = hot == 200;
        if (chot) Hover(cx - pad, cx + cw + pad);
        Text(clockText, D2D1::RectF(cx, 0, cx + cw + 2, h), g_pal.text, 12.5f * k, DWRITE_FONT_WEIGHT_MEDIUM);
        clockZoneX0 = cx - pad; clockZoneX1 = cx + cw + pad;
    }
}

// Panel drag. Past a few pixels the panel's window follows the pointer (we hold
// the mouse capture). A maximised window first restores to its normal size under
// the pointer, as a title-bar drag does; dropping it back on any panel maximises
// it on that monitor. A plain click just focuses the monitor's app.
void Bar::DragWindowTo(POINT c) {
    if (!(GetAsyncKeyState(VK_LBUTTON) & 0x8000)) { EndWindowDrag(c); return; }   // capture lost
    if (!dragWin || !IsWindow(dragWin)) return;
    if (!dragging) {
        if (abs(c.x - pressPt.x) < 6 && abs(c.y - pressPt.y) < 6) return;
        dragging = true;
        RECT wr; GetWindowRect(dragWin, &wr);
        wasZoomed = IsZoomed(dragWin) != FALSE;
        if (wasZoomed) {
            WINDOWPLACEMENT wp = {sizeof(wp)};
            GetWindowPlacement(dragWin, &wp);
            int nw = wp.rcNormalPosition.right - wp.rcNormalPosition.left;
            int nh = wp.rcNormalPosition.bottom - wp.rcNormalPosition.top;
            double fx = (double)(pressPt.x - wr.left) / std::max(1L, wr.right - wr.left);
            ShowWindow(dragWin, SW_RESTORE);
            grab = {(LONG)(fx * nw), (LONG)(16 * scale)};   // pointer stays on its title bar
            SetWindowPos(dragWin, nullptr, c.x - grab.x, c.y - grab.y, nw, nh, SWP_NOZORDER | SWP_NOACTIVATE);
            return;
        }
        grab = {pressPt.x - wr.left, pressPt.y - wr.top};
    }
    SetWindowPos(dragWin, nullptr, c.x - grab.x, c.y - grab.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

void Bar::EndWindowDrag(POINT c) {
    HWND w = dragWin;
    bool moved = dragging;
    dragWin = nullptr;
    dragging = false;
    if (GetCapture() == hwnd) ReleaseCapture();
    if (!w || !IsWindow(w)) return;
    if (moved && wasZoomed) {
        HMONITOR m = MonitorFromPoint(c, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi = {sizeof(mi)};
        GetMonitorInfo(m, &mi);
        int panelPx = (int)(PanelBottom() * DpiScaleForMonitor(m)) + 2;
        if (c.y < mi.rcMonitor.top + panelPx) {   // dropped back on a panel: maximise there
            SetWindowPos(w, nullptr, mi.rcWork.left + 40, mi.rcWork.top + 40, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            ShowWindow(w, SW_MAXIMIZE);
        }
    }
    SetForegroundWindow(w);
}

void Bar::OnMouse(UINT msg, float x, float y, WPARAM wp) {
    if (dragWin) {   // a panel drag is in progress (mouse captured)
        POINT c; GetCursorPos(&c);
        if (msg == WM_MOUSEMOVE) DragWindowTo(c);
        else if (msg == WM_LBUTTONUP) EndWindowDrag(c);
        return;
    }
    int z = -1;
    for (size_t i = 0; i < left.size(); i++) if (x >= left[i].x0 && x < left[i].x1) { z = (int)i; break; }
    int statusId = -1;
    if (z < 0) for (auto &r : right) if (x >= r.x0 && x < r.x1) { statusId = r.id; break; }
    bool onClock = x >= clockZoneX0 && x < clockZoneX1;
    // scrolling over the volume icon changes the volume
    if (msg == WM_MOUSEWHEEL) { if (statusId == 104) { VolumeNudge(GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1 : -1); MenuBarStatus(); } return; }
    int newHot = z >= 0 ? z : (statusId >= 0 ? statusId : (onClock ? 200 : -1));
    if (newHot != hot) { hot = newHot; Invalidate(); }
    // the panel never takes the focus, so a click on it doesn't close these by itself
    if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN) {
        bool opensCenter = statusId >= 100 && statusId != 101 && statusId != 102 && (statusId < 104 || statusId > 106);
        if (!onClock) CalendarHide();
        if (!opensCenter) ControlCenterHide();
    }
    // press on the app name or an empty part of the panel: start a window drag
    bool emptyOrName = (z == 1 || z < 0) && statusId < 0 && !onClock;
    if (msg == WM_LBUTTONDOWN && emptyOrName && target && IsWindow(target)) {
        dragWin = target;
        dragging = false;
        GetCursorPos(&pressPt);
        SetCapture(hwnd);
        return;
    }
    if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN) {
        if (z == 0) OpenLogoMenu(left[0].x0);
        else if (z == 1) { /* app name with no window: nothing to do */ }
        else if (z >= 2 && z - 2 < (int)menus.size()) OpenAppMenu(z - 2, left[z].x0);
        else if (statusId >= 100) OpenStatusMenu(statusId, right_x0_for(statusId));
        else if (onClock) CalendarToggle(anchorAt((clockZoneX0 + clockZoneX1) / 2));
    }
}

float Bar::right_x0_for(int id) {
    for (auto &r : right) if (r.id == id) return r.x0;
    return W() - 40;
}

RECT Bar::anchorAt(float x) {
    RECT wr;
    GetWindowRect(hwnd, &wr);
    RECT a = {wr.left + (int)(x * scale), wr.top, wr.left + (int)(x * scale) + 10, wr.bottom};
    return a;
}

void Bar::OpenLogoMenu(float x) {
    std::vector<MenuItem> m;
    m.push_back({L"About This PC", L"", []() { ShellOpen(L"ms-settings:about"); }});   // System > About
    m.push_back(MenuItem::Sep());
    m.push_back({L"System Settings…", L"", []() { ShellOpen(L"ms-settings:"); }});
    m.push_back({L"Task Manager…", L"", []() { ShellOpen(L"taskmgr.exe"); }});
    m.push_back(MenuItem::Sep());
    m.push_back({L"Sleep", L"", []() { SetSuspendState(FALSE, FALSE, FALSE); }});
    if (IsPwrHibernateAllowed())
        m.push_back({L"Hibernate", L"", []() { SetSuspendState(TRUE, FALSE, FALSE); }});
    m.push_back({L"Restart…", L"", []() { ShowConfirm(L"Restart", L"Close all apps and restart this PC?", L"Restart",
        []() { ShellOpen(L"shutdown.exe", L"/r /t 0"); }); }});
    m.push_back({L"Shut Down…", L"", []() { ShowConfirm(L"Shut Down", L"Close all apps and shut down this PC?", L"Shut Down",
        []() { ShellOpen(L"shutdown.exe", L"/s /t 0"); }); }});
    m.push_back(MenuItem::Sep());
    m.push_back({L"Lock Screen", L"Win+L", []() { LockWorkStation(); }});
    m.push_back({L"Sign Out…", L"", []() { ShowConfirm(L"Sign Out", L"Sign out of Windows?", L"Sign Out",
        []() { ExitWindowsEx(EWX_LOGOFF, 0); }); }});
    RECT a = anchorAt(x);
    PopupMenu(m, a.left, a.bottom, hwnd, 200);
}

void Bar::OpenAppMenu(int i, float x) {
    RECT a = anchorAt(x);
    PopupMenu(menus[i].items, a.left, a.bottom, hwnd, 180);
}

void Bar::OpenStatusMenu(int id, float x) {
    RECT a = anchorAt(x);
    switch (id) {
    case 100: ControlCenterToggle(a); break;
    case 101: ClipboardShow(a); break;
    case 102: {   // caffeine toggle
        g_set.caffeine = !g_set.caffeine;
        CaffeineSet(g_set.caffeine);
        SaveSettings();
        MenuBarRefresh();
        break;
    }
    case 104: OpenWindowsFlyout(0); break;   // Windows' sound output panel, moved under the panel
    case 105: OpenWindowsFlyout(1); break;   // Windows' Wi-Fi list, moved under the panel
    case 106: SpotlightToggle(); break;
    default: ControlCenterToggle(a); break;
    }
}

// ----------------------------------------------------- appbar placement ---
static void RegisterAppBar(Bar *b, bool add) {
    APPBARDATA abd = {sizeof(abd)};
    abd.hWnd = b->hwnd;
    abd.uCallbackMessage = WM_GG_TRAY;
    abd.uEdge = ABE_TOP;
    SHAppBarMessage(add ? ABM_NEW : ABM_REMOVE, &abd);
    b->resv = {};   // a new registration reserves nothing until SETPOS
}

// position the bar window across the top of its monitor, and reserve that strip
// on EVERY monitor so maximized windows stop below it (the AppBar API picks the
// monitor from the rect). The bar must already be registered with ABM_NEW
// before this, or SETPOS reserves nothing.
static void PlaceBar(Bar *b, MONITORINFO &mi) {
    float sc = DpiScaleForMonitor(b->mon);
    int h = (int)(BarH() * sc + 0.5f), gap = (int)(g_set.panelGap * sc + 0.5f);
    // the same gap above and below; with the gap around windows, that strip gives the
    // gap below, so windows sit exactly one gap under the panel, as at the screen edges
    int strip = h + gap + (g_set.windowGap > 0 ? 0 : gap);
    RECT r = mi.rcMonitor;
    r.bottom = r.top + strip;
    if (g_set.menubar) {
        APPBARDATA abd = {sizeof(abd)};
        abd.hWnd = b->hwnd;
        abd.uEdge = ABE_TOP;
        abd.rc = mi.rcMonitor;
        abd.rc.bottom = mi.rcMonitor.top + strip;
        SHAppBarMessage(ABM_QUERYPOS, &abd);
        abd.rc.bottom = abd.rc.top + strip;
        // every SETPOS makes Windows lay out maximized windows again: only when it changes
        if (!EqualRect(&abd.rc, &b->resv)) {
            b->resv = abd.rc;
            SHAppBarMessage(ABM_SETPOS, &abd);
            // Windows takes a moment to move the work area: give the watchdog time
            b->lastFix = GetTickCount64();
        }
        r = abd.rc;
    }
    r = {r.left + gap, r.top + gap, r.right - gap, r.top + gap + h};
    b->placed = r;
    b->Move(r);
    SetWindowPos(b->hwnd, HWND_TOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top,
                 SWP_NOACTIVATE | (b->fsHidden ? 0 : SWP_SHOWWINDOW));
}

static void ReplaceBar(Bar *b) {
    MONITORINFO mi = {sizeof(mi)};
    if (GetMonitorInfo(b->mon, &mi)) PlaceBar(b, mi);
}

// Explorer re-lays out every AppBar when the taskbar's auto-hide state, another
// AppBar, or the display changes, and sends ABN_POSCHANGED. An AppBar that
// doesn't answer with QUERYPOS/SETPOS can lose its reserved strip, and then
// maximized windows slide under the panel.
LRESULT Bar::OnMessage(UINT msg, WPARAM wp, LPARAM, bool &handled) {
    if (msg == WM_GG_TRAY) {
        handled = true;
        if (wp == ABN_POSCHANGED && g_set.menubar) ReplaceBar(this);
        return 0;
    }
    handled = false;
    return 0;
}

// Watchdog: if the monitor's work area no longer starts below the panel, the
// reservation was dropped (Explorer restart races, taskbar state changes).
// Re-register and re-place, at most every 3 s so it can never fight Explorer.
static void EnsureReserved(Bar *b) {
    if (!g_set.menubar) return;
    MONITORINFO mi = {sizeof(mi)};
    if (!GetMonitorInfo(b->mon, &mi)) return;
    RECT wr; GetWindowRect(b->hwnd, &wr);
    if (mi.rcWork.top >= wr.bottom) return;
    ULONGLONG now = GetTickCount64();
    if (now - b->lastFix < 3000) return;
    b->lastFix = now;
    APPBARDATA abd = {sizeof(abd)};
    abd.hWnd = b->hwnd;
    SHAppBarMessage(ABM_REMOVE, &abd);
    RegisterAppBar(b, true);
    PlaceBar(b, mi);
    WindowGapsApply();   // back inside the panel
}

static BOOL CALLBACK MonCb(HMONITOR mon, HDC, LPRECT, LPARAM) {
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfo(mon, &mi);
    Bar *b = new Bar();
    b->mon = b->home = mon;
    b->primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    float sc = DpiScaleForMonitor(mon);
    RECT r = mi.rcMonitor;
    r.bottom = r.top + (int)(BarH() * sc + 0.5f);
    // Windows' blurred glass only comes in rectangles, so a panel with round corners
    // draws its own see-through glass, as the Dock does
    b->Create(g_set.panelRound > 0 ? Surface::Layered : Surface::Glass, L"GoldenGateMenuBar", WS_EX_TOPMOST | WS_EX_NOACTIVATE, r, nullptr, false);
    // glassy translucent bar: low-alpha tint over a live blur of what's behind
    if (b->kind == Surface::Glass) EnableAcrylic(b->hwnd, PanelTint());
    g_bars.push_back(b);
    // monitors can change under a running full-screen app (a game switching the
    // resolution): don't flash the panel over it
    b->fsHidden = MonitorHasFullscreen(mon);
    // register first (so the later SETPOS actually reserves space), then place
    RegisterAppBar(b, true);
    PlaceBar(b, mi);
    b->Rebuild();
    if (!b->fsHidden) b->Show(true, false);
    return TRUE;
}

void MenuBarStatus() {
    int v = VolumeLevel(), n = NetworkKind();
    if (v == g_vol && n == g_net) return;
    g_vol = v; g_net = n;
    for (auto *b : g_bars) b->Invalidate();
}
void MenuBarRelayout() { for (auto *b : g_bars) { ReplaceBar(b); b->Invalidate(); } }
void MenuBarReshape() {
    // a round panel is a different kind of window (see MonCb)
    if (!g_bars.empty() && (g_bars[0]->kind == Surface::Layered) != (g_set.panelRound > 0)) { MenuBarStop(); MenuBarStart(); }
    for (auto *b : g_bars) b->Invalidate();
}

void CALLBACK MenuBarTimer(HWND, UINT, UINT_PTR, DWORD) {
    MenuBarStatus();
    for (auto *b : g_bars) {
        b->Invalidate();   // clock tick
        EnsureReserved(b);
        // Windows moves windows around when monitors come and go: put it back
        RECT wr;
        if (GetWindowRect(b->hwnd, &wr) && !EqualRect(&wr, &b->placed)) ReplaceBar(b);
        // stay above a newly-activated or maximized window (not a full-screen one)
        if (!b->fsHidden)
            SetWindowPos(b->hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
}

// A full-screen app (YouTube full screen, F11, a game) gets the whole monitor:
// hide that monitor's panel, and bring it back when the app leaves full screen
// or another window comes to the top. The strip stays reserved meanwhile, so
// maximized windows don't jump.
void MenuBarFullscreenSync() {
    for (auto *b : g_bars) {
        bool fs = MonitorHasFullscreen(b->mon);
        // compare with the real visibility too, as the Dock does
        if (fs == b->fsHidden && (!fs || !IsWindowVisible(b->hwnd))) continue;
        b->fsHidden = fs;
        if (fs) ShowWindow(b->hwnd, SW_HIDE);
        else SetWindowPos(b->hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
}

void MenuBarRetint() {
    for (auto *b : g_bars) {
        if (b->kind == Surface::Glass) EnableAcrylic(b->hwnd, PanelTint());
        else b->Invalidate();
    }
    DockRetint();   // the same glass
}

void MenuBarReassert() {
    for (auto *b : g_bars)
        if (!b->fsHidden)
            SetWindowPos(b->hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

void MenuBarStart() {
    if (!g_bars.empty() || !g_set.menubar) return;
    MenuBarStatus();
    EnumDisplayMonitors(nullptr, nullptr, MonCb, 0);
    g_timer = SetTimer(nullptr, 0, g_set.clockSeconds ? 1000 : 2000, MenuBarTimer);
    WindowGapsApply();   // after the panel, so it stacks inside it
}

void MenuBarStop() {
    if (g_timer) { KillTimer(nullptr, g_timer); g_timer = 0; }
    for (auto *b : g_bars) {
        RegisterAppBar(b, false);
        b->Destroy();
        delete b;
    }
    g_bars.clear();
    // release the reserved strip
    APPBARDATA abd = {sizeof(abd)};
    SHAppBarMessage(ABM_REMOVE, &abd);
}

void MenuBarRefresh() {
    for (auto *b : g_bars) b->Rebuild();
}

// ------------------------------------------------------------ window gap ---
// Space between maximized windows and the panel, the Dock and the screen edges.
// Windows keeps maximized windows out of strips reserved with the AppBar API, the
// same way as the panel's, so each screen edge gets an invisible window reserving
// a strip as wide as the gap. Registered after the panel and the Dock, it stacks
// inside them. Removed on exit; Windows drops them anyway if Golden Gate stops.
struct GapStrip { HWND hwnd; HMONITOR mon; UINT edge; RECT last; };
static std::vector<GapStrip> g_gaps;

static void PlaceGap(GapStrip &s) {
    MONITORINFO mi = {sizeof(mi)};
    if (!GetMonitorInfo(s.mon, &mi)) return;
    int g = std::max(1, (int)(g_set.windowGap * DpiScaleForMonitor(s.mon) + 0.5f));
    APPBARDATA abd = {sizeof(abd)};
    abd.hWnd = s.hwnd;
    abd.uEdge = s.edge;
    auto size = [&](RECT &r) {
        if (s.edge == ABE_LEFT) r.right = r.left + g;
        else if (s.edge == ABE_RIGHT) r.left = r.right - g;
        else if (s.edge == ABE_TOP) r.bottom = r.top + g;
        else r.top = r.bottom - g;
    };
    abd.rc = mi.rcMonitor;
    size(abd.rc);
    SHAppBarMessage(ABM_QUERYPOS, &abd);   // moves it inside the panel or the Dock
    size(abd.rc);
    if (EqualRect(&abd.rc, &s.last)) return;   // unchanged: don't make Windows lay out again
    s.last = abd.rc;
    SHAppBarMessage(ABM_SETPOS, &abd);
}

static LRESULT CALLBACK GapProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_GG_TRAY) {   // Windows re-laid out the reserved strips
        if (wp == ABN_POSCHANGED)
            for (auto &s : g_gaps) if (s.hwnd == h) PlaceGap(s);
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}

static BOOL CALLBACK GapMonCb(HMONITOR mon, HDC, LPRECT, LPARAM) {
    for (UINT edge : {ABE_LEFT, ABE_TOP, ABE_RIGHT, ABE_BOTTOM}) {
        HWND h = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"GoldenGateGap", L"", WS_POPUP, 0, 0, 0, 0,
                                 nullptr, nullptr, g_inst, nullptr);   // never shown
        if (!h) continue;
        APPBARDATA abd = {sizeof(abd)};
        abd.hWnd = h;
        abd.uCallbackMessage = WM_GG_TRAY;
        if (!SHAppBarMessage(ABM_NEW, &abd)) { DestroyWindow(h); continue; }
        g_gaps.push_back({h, mon, edge, {}});
        PlaceGap(g_gaps.back());
    }
    return TRUE;
}

void WindowGapsStop() {
    for (auto &s : g_gaps) {
        APPBARDATA abd = {sizeof(abd)};
        abd.hWnd = s.hwnd;
        SHAppBarMessage(ABM_REMOVE, &abd);
        DestroyWindow(s.hwnd);
    }
    g_gaps.clear();
}

// (re)build the strips; called after the panel or the Dock re-register theirs
// Every change to a reserved strip makes Windows lay out all maximized windows
// again; changes made back to back are merged into one. So a new gap resizes the
// strips that are already there, all at once, instead of removing and adding them
// (which made every window jump several times).
void GapApply() {
    GapSync();
    MenuBarRelayout();
    DockRelayout();
    if (g_set.windowGap <= 0) WindowGapsStop();
    else if (g_gaps.empty()) WindowGapsApply();
    else for (auto &s : g_gaps) PlaceGap(s);
    WindowFillRefit();
}

void WindowGapsApply() {
    WindowGapsStop();
    WindowFillRefit();   // runs a moment later, once Windows has moved the work area
    if (g_set.windowGap <= 0) return;
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc = {sizeof(wc)};
        wc.lpfnWndProc = GapProc;
        wc.hInstance = g_inst;
        wc.lpszClassName = L"GoldenGateGap";
        registered = RegisterClassExW(&wc) != 0;
    }
    EnumDisplayMonitors(nullptr, nullptr, GapMonCb, 0);
}

// ---------------------------------------------------------------- window corners
// Settings > Windows > Window corners. Uses DWM's documented corner preference
// (DWMWA_WINDOW_CORNER_PREFERENCE) on other apps' main windows. It lasts only as
// long as the window, and every window touched is put back to Windows' default
// when the option is turned off or Golden Gate quits.
//
// Windows always draws a maximized window square, whatever is asked. So with
// Small or Round (and "Keep maximized windows round"), a window that gets
// maximized is turned back into a normal window filling the same space: the
// work area, which already leaves the panel, the Dock and the gap free. Pressing
// maximize on it again returns it to its size from before. Turning the option
// off or quitting maximizes those windows again, as they were.
static HWINEVENTHOOK g_cornerShow = nullptr, g_cornerFg = nullptr, g_fillHook = nullptr;
static std::vector<HWND> g_cornered;
struct Filled { HWND h; RECT before, fill; };   // placement rects: its size from before, and the space it fills
struct FillCount { HWND h; ULONGLONG t0; int n; };
static std::vector<FillCount> g_fillCount;
static std::vector<Filled> g_filled;
static std::vector<HWND> g_fillGiveUp;   // apps that maximize themselves again at once: left alone

static int CornerPref() {   // setting -> DWM_WINDOW_CORNER_PREFERENCE
    switch (g_set.windowCorners) {
        case 1: return 1;    // DWMWCP_DONOTROUND
        case 2: return 3;    // DWMWCP_ROUNDSMALL
        case 3: return 2;    // DWMWCP_ROUND
    }
    return 0;                // DWMWCP_DEFAULT
}
static bool FillOn() { return g_set.fillMaximized && (g_set.windowCorners == 2 || g_set.windowCorners == 3); }

static bool CornerTarget(HWND h) {
    if (!h || !IsWindowVisible(h) || GetAncestor(h, GA_ROOT) != h) return false;
    LONG st = GetWindowLongW(h, GWL_STYLE), ex = GetWindowLongW(h, GWL_EXSTYLE);
    if (st & WS_CHILD) return false;
    if ((st & WS_CAPTION) != WS_CAPTION && !(st & WS_THICKFRAME)) return false;   // menus, tooltips, popups
    if (ex & (WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    return pid != GetCurrentProcessId();
}

static void CornerSet(HWND h) {
    if (!CornerTarget(h)) return;
    int p = CornerPref();
    if (FAILED(DwmSetWindowAttribute(h, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &p, sizeof(p)))) return;
    if (std::find(g_cornered.begin(), g_cornered.end(), h) != g_cornered.end()) return;
    if (g_cornered.size() >= 256)   // forget windows that have closed
        g_cornered.erase(std::remove_if(g_cornered.begin(), g_cornered.end(), [](HWND w) { return !IsWindow(w); }),
                         g_cornered.end());
    g_cornered.push_back(h);
}

static bool Near(const RECT &a, const RECT &b) {
    return abs(a.left - b.left) <= 3 && abs(a.top - b.top) <= 3 && abs(a.right - b.right) <= 3 && abs(a.bottom - b.bottom) <= 3;
}

// make h, now normal, cover its monitor's work area exactly: the window rect
// includes invisible resize borders, so measure them and add them back
static void FillTo(HWND h) {
    MONITORINFO mi = {sizeof(mi)};
    if (!GetMonitorInfo(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi)) return;
    RECT wr, fr;
    if (!GetWindowRect(h, &wr) || FAILED(DwmGetWindowAttribute(h, DWMWA_EXTENDED_FRAME_BOUNDS, &fr, sizeof(fr)))) return;
    RECT want = {mi.rcWork.left - (fr.left - wr.left), mi.rcWork.top - (fr.top - wr.top),
                 mi.rcWork.right + (wr.right - fr.right), mi.rcWork.bottom + (wr.bottom - fr.bottom)};
    if (!EqualRect(&want, &wr))
        SetWindowPos(h, nullptr, want.left, want.top, want.right - want.left, want.bottom - want.top,
                     SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

static bool Fillable(HWND h) {
    if (!CornerTarget(h)) return false;
    LONG st = GetWindowLongW(h, GWL_STYLE);
    // a resizable window with a maximize button (full-screen apps and games have neither)
    return (st & WS_THICKFRAME) && (st & WS_MAXIMIZEBOX) &&
           std::find(g_fillGiveUp.begin(), g_fillGiveUp.end(), h) == g_fillGiveUp.end();
}

static void FillWindow(HWND h) {
    if (!IsZoomed(h) || IsIconic(h) || !Fillable(h)) return;
    WINDOWPLACEMENT wp = {sizeof(wp)};
    if (!GetWindowPlacement(h, &wp)) return;
    // an app that maximizes itself again at once would bounce for ever: leave it alone
    ULONGLONG now = GetTickCount64();
    auto c = std::find_if(g_fillCount.begin(), g_fillCount.end(), [h](const FillCount &f) { return f.h == h; });
    if (c == g_fillCount.end()) {
        g_fillCount.erase(std::remove_if(g_fillCount.begin(), g_fillCount.end(), [now](const FillCount &f) { return now - f.t0 > 3000; }), g_fillCount.end());
        g_fillCount.push_back({h, now, 0});
        c = g_fillCount.end() - 1;
    } else if (now - c->t0 > 3000) { c->t0 = now; c->n = 0; }
    if (++c->n > 4) { g_fillGiveUp.push_back(h); return; }
    auto it = std::find_if(g_filled.begin(), g_filled.end(), [h](const Filled &f) { return f.h == h; });
    if (it != g_filled.end()) {
        // maximize pressed on a window we filled: back to its size from before
        if (Near(wp.rcNormalPosition, it->fill)) {
            wp.showCmd = SW_SHOWNORMAL;
            wp.flags = 0;
            wp.rcNormalPosition = it->before;
            SetWindowPlacement(h, &wp);
            g_filled.erase(it);
            return;
        }
    }
    RECT before = wp.rcNormalPosition;
    wp.showCmd = SW_SHOWNORMAL;   // normal again, straight into the space (no trip to its old size)
    wp.flags = 0;
    MONITORINFO mi = {sizeof(mi)}, pm = {sizeof(pm)};
    GetMonitorInfo(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mi);
    GetMonitorInfo(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &pm);
    wp.rcNormalPosition = mi.rcWork;   // placement rects are relative to the main monitor's work area
    OffsetRect(&wp.rcNormalPosition, -pm.rcWork.left, -pm.rcWork.top);
    SetWindowPlacement(h, &wp);
    FillTo(h);
    WINDOWPLACEMENT now2 = {sizeof(now2)};
    GetWindowPlacement(h, &now2);
    if (it != g_filled.end()) { it->fill = now2.rcNormalPosition; return; }
    g_filled.erase(std::remove_if(g_filled.begin(), g_filled.end(), [](const Filled &f) { return !IsWindow(f.h); }), g_filled.end());
    g_filled.push_back({h, before, now2.rcNormalPosition});
}

static void CALLBACK FillEvent(HWINEVENTHOOK, DWORD, HWND h, LONG obj, LONG child, DWORD, DWORD) {
    if (obj == OBJID_WINDOW && child == CHILDID_SELF && h && IsZoomed(h)) FillWindow(h);
}

// the work area moved (gap, panel, Dock): windows still filling the old one follow
void WindowFillRefit() {
    static UINT_PTR timer = 0;
    if (g_filled.empty()) return;
    if (timer) KillTimer(nullptr, timer);
    // Windows moves the work area a moment after the strips change
    timer = SetTimer(nullptr, 0, 900, [](HWND, UINT, UINT_PTR id, DWORD) {
        KillTimer(nullptr, id);
        for (auto &f : g_filled) {
            WINDOWPLACEMENT wp = {sizeof(wp)};
            if (!IsWindow(f.h) || IsZoomed(f.h) || IsIconic(f.h) || !GetWindowPlacement(f.h, &wp)) continue;
            if (!Near(wp.rcNormalPosition, f.fill)) continue;   // the user has moved or resized it
            FillTo(f.h);
            if (GetWindowPlacement(f.h, &wp)) f.fill = wp.rcNormalPosition;
        }
    });
}

static void CALLBACK CornerEvent(HWINEVENTHOOK, DWORD, HWND h, LONG obj, LONG child, DWORD, DWORD) {
    if (obj == OBJID_WINDOW && child == CHILDID_SELF) CornerSet(h);
}

void WindowCornersStop() {
    for (HWINEVENTHOOK *k : {&g_cornerShow, &g_cornerFg, &g_fillHook})
        if (*k) { UnhookWinEvent(*k); *k = nullptr; }
    int def = 0;   // DWMWCP_DEFAULT: back to how Windows draws it
    for (HWND h : g_cornered)
        if (IsWindow(h)) DwmSetWindowAttribute(h, 33, &def, sizeof(def));
    g_cornered.clear();
    // windows still filling the space: maximized again, with their old size to restore to
    for (auto &f : g_filled) {
        WINDOWPLACEMENT wp = {sizeof(wp)};
        if (!IsWindow(f.h) || IsZoomed(f.h) || IsIconic(f.h) || !GetWindowPlacement(f.h, &wp)) continue;
        if (!Near(wp.rcNormalPosition, f.fill)) continue;
        wp.showCmd = SW_SHOWMAXIMIZED;
        wp.flags = 0;
        wp.rcNormalPosition = f.before;
        SetWindowPlacement(f.h, &wp);
    }
    g_filled.clear();
    g_fillGiveUp.clear();
    g_fillCount.clear();
}

void WindowCornersApply() {
    WindowCornersStop();
    if (!CornerPref()) return;
    EnumWindows([](HWND h, LPARAM) -> BOOL { CornerSet(h); return TRUE; }, 0);
    g_cornerShow = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, CornerEvent, 0, 0,
                                   WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    g_cornerFg = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, CornerEvent, 0, 0,
                                 WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (!FillOn()) return;
    EnumWindows([](HWND h, LPARAM) -> BOOL { FillWindow(h); return TRUE; }, 0);
    // maximizing moves the window: one event per change of size or place
    g_fillHook = SetWinEventHook(EVENT_OBJECT_LOCATIONCHANGE, EVENT_OBJECT_LOCATIONCHANGE, nullptr, FillEvent, 0, 0,
                                 WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
}
