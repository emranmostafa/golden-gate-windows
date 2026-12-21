// The Dock: a translucent rounded bar at the bottom centre of the primary
// monitor. Pinned apps + running apps, a running dot under each, magnification
// on hover, a Downloads stack and the Trash. Reserves space with the AppBar
// API when not in auto-hide. Layered (per-pixel alpha) so the rounded glass
// edges look right.
#include "common.h"

struct DockItem {
    std::wstring id;        // app id, or "::downloads" / "::trash"
    std::wstring label;
    bool pinned = false;
    bool running = false;
    bool separatorBefore = false;
    std::vector<HWND> windows;
    IWICBitmapSource *icon = nullptr;
    float curSize = 0;      // animated size
    float bounce = 0;       // launch bounce phase
};

struct Dock : Surface {
    std::vector<DockItem> items;
    int hot = -1;
    float hoverX = -1;
    int dragIndex = -1;      // pinned icon being dragged (-1 = none)
    bool dragging = false;   // moved past the drag threshold
    float dragGrabX = 0;
    int baseSet = 52, maxSet = 52;   // icon sizes from Settings
    int base = 52, maxs = 52;        // sizes in use: smaller when the Dock wouldn't fit the monitor
    float gap = 6, padX = 12, padY = 12;   // the same space around the icons on every side
    UINT_PTR anim = 0;
    bool reserved = false;
    RECT fanAnchor = {};

    float reveal = 1.f, revealTarget = 1.f;   // 1 shown, 0 hidden (slid down)
    // the slide is time-based (eased over a fixed duration, ~60fps timer while it
    // runs) so uneven timer ticks don't make it stutter
    float revealFrom = 1.f;
    double revealStart = 0, revealDur = 0;     // ms
    UINT_PTR revealTimer = 0;
    ULONGLONG hideSince = 0;                   // when "should hide" began (hide delay)
    void SetRevealTarget(float t);
    void RevealStep();
    RECT shownRect = {};                        // the dock's rect when fully shown
    float contentW = 0;                         // current (magnified) content width, logical px
    int monBottom = 0;                          // its monitor's bottom edge, screen px
    bool monitorBelow = false;                  // another monitor touches the bottom edge
    int clipH = -1;                             // rows of the window left showing (-1: all)
    float winW = 0;                             // fixed window width (fully-magnified bound)
    UINT_PTR intelliTimer = 0;
    DWORD lastOverlapCheck = 0;                 // throttle the EnumWindows overlap scan
    bool lastOverlapped = false;
    void Rebuild();
    LRESULT OnMessage(UINT msg, WPARAM wp, LPARAM lp, bool &handled) override;
    void Relayout(bool animate);
    void OnPaint() override;
    void OnMouse(UINT msg, float x, float y, WPARAM) override;
    void OnMouseLeave() override {
        if (dragIndex >= 0 && GetCapture() == hwnd) return;   // mid-drag: we still own the mouse
        hoverX = -1; hot = -1; Relayout(true);
    }
    void EndDrag(bool commit);
    float TargetSize(float center, float cursor);
    int HitItem(float x);
    void Activate(int i, bool rightClick);
    void Downloads();
    float x_of(int i);
    int MenuBottom(const RECT &a);
    float x_of_downloads();
    void PositionWindow();
    int SlabPx() { return (int)((base + padY * 2 + 1) * scale + 0.5f); }   // the visible bar; the window is taller
    bool Overlapped();
    bool CursorAtEdge();
    void IntelliTick();
};

static Dock *g_dock = nullptr;
static bool g_dockFsHidden = false;   // hidden because a full-screen app covers its monitor
bool DownloadsFanOpen();

// Icon for a running app that has no app-list icon. Tries, in order: its AppsFolder
// entry by app ID (Store apps, Chrome/Edge web apps), the themed icon, the exe's
// own hi-res icon, then the window's icon. Cached per app so the once-a-second
// Dock refresh never re-extracts (the old path leaked a new bitmap every rebuild)
// and never blocks on a hung app (timeout instead of a plain SendMessage).
// A window can name its taskbar icon itself via System.AppUserModel.
// RelaunchIconResource ("path,index" or "path,-resourceId"); the taskbar uses it,
// so do we. Extracted at 128px rather than the taskbar's small size.
static const PROPERTYKEY GG_PKEY_RelaunchIconResource =
    {{0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 3};
static IWICBitmapSource *RelaunchIcon(HWND w) {
    IPropertyStore *ps = nullptr;
    if (FAILED(SHGetPropertyStoreForWindow(w, IID_PPV_ARGS(&ps))) || !ps) return nullptr;
    IWICBitmapSource *icon = nullptr;
    PROPVARIANT pv;
    PropVariantInit(&pv);
    if (SUCCEEDED(ps->GetValue(GG_PKEY_RelaunchIconResource, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal && *pv.pwszVal) {
        std::wstring res = pv.pwszVal;
        int index = 0;
        size_t comma = res.rfind(L',');
        if (comma != std::wstring::npos) { index = _wtoi(res.c_str() + comma + 1); res = res.substr(0, comma); }
        res.erase(std::remove(res.begin(), res.end(), L'"'), res.end());
        wchar_t path[MAX_PATH];
        ExpandEnvironmentStringsW(res.c_str(), path, MAX_PATH);
        HICON big = nullptr;
        if (SHDefExtractIconW(path, index, 0, &big, nullptr, MAKELONG(128, 16)) == S_OK && big) {
            icon = WicFromHIcon(big);   // copies the pixels
            DestroyIcon(big);
        }
    }
    PropVariantClear(&pv);
    ps->Release();
    return icon;
}

static IWICBitmapSource *RunningIcon(const std::wstring &key, HWND w) {
    static std::map<std::wstring, IWICBitmapSource *> cache;
    std::wstring ck = (g_set.iconStyle ? L"t:" : L"o:") + key;
    auto f = cache.find(ck);
    if (f != cache.end()) return f->second;
    IWICBitmapSource *icon = nullptr;
    HWND real = RealAppWindow(w);
    std::wstring aumid = WindowAumid(real);
    std::wstring exe = WindowExe(w);
    // same order as the taskbar: the icon the window names for itself, then its
    // app-list entry by app ID, then the program's own icon, then the window icon.
    // (macOS style puts the bundled set first; File Explorer always keeps Finder.)
    if (g_set.iconStyle || exe == L"explorer.exe") icon = IconForExe(exe, aumid, 128);
    if (!icon) icon = RelaunchIcon(real);
    if (!icon && real != w) icon = RelaunchIcon(w);
    if (!icon && !aumid.empty()) icon = ShellItemIcon(L"shell:AppsFolder\\" + aumid, 128);
    if (!icon && exe != L"applicationframehost.exe") {
        DWORD pid = 0;
        GetWindowThreadProcessId(real, &pid);
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (p) {
            wchar_t path[MAX_PATH];
            DWORD n = MAX_PATH;
            if (QueryFullProcessImageNameW(p, 0, path, &n)) {
                icon = ExeNativeIcon(path);   // big non-256 icons the shell would frame
                if (!icon) icon = ShellItemIcon(path, 128);
            }
            CloseHandle(p);
        }
    }
    if (!icon) {
        DWORD_PTR r = 0;
        if (SendMessageTimeoutW(w, WM_GETICON, ICON_BIG, 0, SMTO_ABORTIFHUNG | SMTO_BLOCK, 200, &r) && r)
            icon = WicFromHIcon((HICON)r);
        if (!icon) { HICON hi = (HICON)GetClassLongPtrW(w, GCLP_HICON); if (hi) icon = WicFromHIcon(hi); }
    }
    if (!icon) icon = IconForExe(exe, aumid, 128);
    cache[ck] = icon;
    return icon;
}

// recent files in the Downloads folder, newest first
static std::vector<std::wstring> RecentDownloads(int max) {
    std::vector<std::pair<FILETIME, std::wstring>> v;
    std::wstring dir = KnownFolder(FOLDERID_Downloads);
    if (dir.empty()) return {};
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(JoinPath(dir, L"*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) return {};
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_HIDDEN) continue;
        if (fd.cFileName[0] == L'.') continue;
        std::wstring name = fd.cFileName;
        if (name.size() > 9 && Lower(name).substr(name.size() - 9) == L".crdownload") continue;
        v.push_back({fd.ftLastWriteTime, JoinPath(dir, name)});
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(v.begin(), v.end(), [](auto &a, auto &b) { return CompareFileTime(&a.first, &b.first) > 0; });
    std::vector<std::wstring> r;
    for (auto &p : v) { if ((int)r.size() >= max) break; r.push_back(p.second); }
    return r;
}

void Dock::Rebuild() {
    // a refresh mid-drag (focus change, app opened) would put the icons back in
    // the saved order under the pointer; the drop rebuilds anyway
    if (dragging) return;
    std::vector<DockItem> old = std::move(items);
    items.clear();
    auto prevSize = [&](const std::wstring &id) -> float {
        for (auto &o : old) if (o.id == id) return o.curSize;
        return (float)base;
    };
    // migrate pins saved under a bare exe name to their real app id
    bool pinsChanged = false;
    std::vector<std::wstring> pins;
    for (auto &pid : g_set.pinned) {
        std::wstring c = CanonicalAppId(pid);
        if (c != pid) pinsChanged = true;
        if (std::find(pins.begin(), pins.end(), c) == pins.end()) pins.push_back(c);
        else pinsChanged = true;
    }
    if (pinsChanged) { g_set.pinned = pins; SaveSettings(); }
    // pinned first
    for (auto &pid : g_set.pinned) {
        DockItem it;
        it.id = pid;
        it.pinned = true;
        const AppEntry *a = FindApp(pid);
        it.label = a ? a->name : FileNameOf(pid);
        it.icon = AppIcon(pid, 128, false);
        it.curSize = prevSize(pid);
        items.push_back(it);
    }
    // running apps not already pinned, grouped by exe/aumid
    auto wins = ListAppWindows();
    std::map<std::wstring, std::vector<HWND>> groups;
    std::map<std::wstring, std::wstring> groupId;
    for (auto &w : wins) {
        std::wstring key = !w.aumid.empty() ? w.aumid : w.exe;
        if (key.empty()) continue;
        groups[key].push_back(w.hwnd);
        if (!groupId.count(key)) {
            // find a matching app id for launching/icon
            const AppEntry *match = FindAppForWindow(w.aumid, w.exe);
            std::wstring id = match ? match->id : !w.aumid.empty() ? w.aumid : w.exe;
            groupId[key] = id;
        }
    }
    // An app's windows can arrive in several groups that map to the same Dock item
    // (SessionX gives each window its own app ID): merge them all, rather than the
    // last group replacing the others and those windows going missing.
    auto addWindows = [](DockItem &it, const std::vector<HWND> &ws) {
        it.running = true;
        for (HWND w : ws)
            if (std::find(it.windows.begin(), it.windows.end(), w) == it.windows.end()) it.windows.push_back(w);
    };
    for (auto &it : items)
        for (auto &g : groups)
            if (groupId[g.first] == it.id) addWindows(it, g.second);
    for (auto &g : groups) {
        std::wstring id = groupId[g.first];
        bool have = false;
        for (auto &it : items) if (it.id == id) { addWindows(it, g.second); have = true; break; }
        if (have) continue;
        DockItem it;
        it.id = id;
        it.running = true;
        it.windows = g.second;
        const AppEntry *a = FindApp(id);
        it.label = a ? a->name : AppNameFor(g.second[0]);
        it.icon = AppIcon(id, 128, false);
        if (!it.icon && !g.second.empty()) it.icon = RunningIcon(g.first, g.second[0]);
        it.curSize = prevSize(id);
        items.push_back(it);
    }
    // pinned apps whose app-list icon didn't resolve: use the running window's
    // and the bundled set only when the app has no icon of its own anywhere
    for (auto &it : items) {
        if (!it.icon && !it.windows.empty()) it.icon = RunningIcon(it.id, it.windows[0]);
        if (!it.icon) it.icon = AppIcon(it.id, 128);
    }
    // Golden Gate's own Settings window, shown as a running app while it's open
    HWND gs = SettingsHwnd();
    if (gs) {
        static IWICBitmapSource *ggIcon = nullptr;
        if (!ggIcon) {
            // the app's own icon, built into GoldenGate.exe (an installed copy has no
            // assets folder; the PNG next to a development build is the fallback)
            if (HICON hi = (HICON)LoadImageW(g_inst, MAKEINTRESOURCEW(1), IMAGE_ICON, 256, 256, LR_DEFAULTCOLOR)) {
                ggIcon = WicFromHIcon(hi);
                DestroyIcon(hi);
            }
            if (!ggIcon) ggIcon = LoadWicFile(JoinPath(g_dir, L"assets\\GoldenGate.png"));
        }
        DockItem it;
        it.id = L"::ggsettings";
        it.label = L"Golden Gate";
        it.running = true;
        it.windows = {gs};
        it.icon = ggIcon;
        it.curSize = prevSize(it.id);
        items.push_back(it);
    }
    // Downloads + Trash at the end
    DockItem dl;
    dl.id = L"::downloads";
    dl.label = L"Downloads";
    dl.separatorBefore = true;
    dl.icon = ThemedIcon(L"blue-folder-download");
    dl.curSize = prevSize(dl.id);
    items.push_back(dl);
    DockItem tr;
    tr.id = L"::trash";
    tr.label = L"Trash";
    SHQUERYRBINFO rb = {sizeof(rb)};
    SHQueryRecycleBinW(nullptr, &rb);
    tr.icon = ThemedIcon(rb.i64NumItems > 0 ? L"user-trash-full" : L"user-trash");
    tr.curSize = prevSize(tr.id);
    items.push_back(tr);
    Relayout(false);
}

float Dock::TargetSize(float center, float cursor) {
    if (!g_set.dockMagnify || cursor < 0) return (float)base;
    float d = fabsf(center - cursor);
    float reach = (maxs) * 2.2f;
    if (d > reach) return (float)base;
    float t = 1 - d / reach;
    t = t * t * (3 - 2 * t);
    return base + (maxs - base) * t;
}

void Dock::Relayout(bool animate) {
    // compute target sizes along the row given the hovered x
    int n = (int)items.size();
    if (n == 0) return;
    MONITORINFO mi = {sizeof(mi)};
    if (!GetMonitorInfo(home, &mi)) return;   // unplugged: about to be rebuilt
    float scl = scale;
    float workW = (mi.rcWork.right - mi.rcWork.left) / scl - 16;
    // too many icons for this monitor (a small one, or a high scale): shrink them to
    // fit, as macOS does. Magnification widens the row by about three icons' growth.
    gap = (float)g_set.dockSpacing;
    float fixedW = padX * 2 + gap * (n - 1);
    for (auto &it : items) if (it.separatorBefore) fixedW += 10;
    base = baseSet; maxs = maxSet;
    while (base > 16 && fixedW + base * n + (maxs - base) * 3 > workW) {
        base--;
        maxs = std::max(base, maxSet * base / baseSet);
    }
    // first pass with current sizes to find centres, then size with magnification
    std::vector<float> sz(n);
    float total = padX * 2;
    for (int i = 0; i < n; i++) { sz[i] = (float)base; total += sz[i] + (i ? gap : 0); if (items[i].separatorBefore) total += 10; }
    // place, measure centres relative to the dock's left, then magnify by cursor
    float cursorX = hoverX;
    // iterate twice for stable magnification
    for (int pass = 0; pass < 2; pass++) {
        float x = padX;
        total = padX * 2;
        for (int i = 0; i < n; i++) {
            if (items[i].separatorBefore) { x += 10; total += 10; }
            float center = x + sz[i] / 2;
            float t = TargetSize(center, cursorX);
            sz[i] = t;
            x += sz[i] + gap;
            total += sz[i] + (i ? gap : 0);
        }
    }
    // animate current sizes toward targets
    for (int i = 0; i < n; i++) {
        if (animate) items[i].curSize += (sz[i] - items[i].curSize) * 0.35f;
        else items[i].curSize = sz[i];
    }
    // current (magnified) content width
    float w = padX * 2;
    for (int i = 0; i < n; i++) { w += items[i].curSize + (i ? gap : 0); if (items[i].separatorBefore) w += 10; }
    contentW = w;
    // The window is a FIXED size, sized to the fully-magnified bound, so its
    // width never changes as icons magnify. That means Move() never sees a size
    // change, so the render target / DIB / icon-bitmap cache are never torn down
    // and rebuilt per frame (see PERFORMANCE_AUDIT.md, P0). Content is centred.
    float maxW = padX * 2;
    for (int i = 0; i < n; i++) { maxW += (float)maxs + (i ? gap : 0); if (items[i].separatorBefore) maxW += 10; }
    float dockH = (float)maxs + padY + 1 + 30;   // room for the name tag above a full-size icon
    winW = std::min(maxW + 12, workW);   // a little room for the shadow at the ends
    winW = std::max(winW, contentW);                 // never clip the content
    int pw = (int)(winW * scl + 0.5f), ph = (int)(dockH * scl + 0.5f);
    int cx = (mi.rcWork.left + mi.rcWork.right) / 2;
    int bottom = monBottom = mi.rcMonitor.bottom;
    int margin = (int)(g_set.dockGap * scl);
    shownRect = {cx - pw / 2, bottom - ph - margin, cx + pw / 2, bottom - margin};
    RECT under = {shownRect.left, bottom, shownRect.right, bottom + ph};
    monitorBelow = MonitorFromRect(&under, MONITOR_DEFAULTTONULL) != nullptr;
    PositionWindow();
    Invalidate();
}

// slide the window between shown (reveal 1) and hidden just off the bottom
// (reveal 0, a 3px sliver left to catch the edge-reveal).
void Dock::PositionWindow() {
    if (shownRect.right == shownRect.left) return;
    int ph = shownRect.bottom - shownRect.top;
    int hiddenTop = monBottom;   // fully off the bottom
    int top = (int)lroundf(hiddenTop + (shownRect.top - hiddenTop) * reveal);
    RECT r = {shownRect.left, top, shownRect.right, top + ph};
    // with a monitor underneath, sliding down would show the Dock on that one: cut
    // off whatever is past this monitor's bottom edge
    int clip = -1;
    if (monitorBelow) {
        int vis = monBottom - top;
        if (vis < ph) clip = std::max(0, vis);
    }
    auto cut = [&] {
        clipH = clip;
        SetWindowRgn(hwnd, clip < 0 ? nullptr : CreateRectRgn(0, 0, r.right - r.left, clip), TRUE);
    };
    // going down, cut first and then move; going up, the other way round
    int was = clipH < 0 ? ph : clipH, now = clip < 0 ? ph : clip;
    if (hwnd && now < was) cut();
    // sliding only: move the window. A layered window keeps its pixels, so there's
    // no need to redraw the whole Dock on every animation frame.
    if (hwnd && r.right - r.left == width && r.bottom - r.top == height) {
        SetWindowPos(hwnd, nullptr, r.left, r.top, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    } else {
        Move(r);
    }
    if (hwnd && now > was) cut();
}

// a top-level window on the dock's monitor overlaps the shown dock area
struct OverlapScan { RECT dock; HMONITOR mon; bool hit; };
static BOOL CALLBACK OverlapCb(HWND h, LPARAM lp) {
    auto *s = (OverlapScan *)lp;
    if (!IsWindowVisible(h) || IsIconic(h) || GetWindow(h, GW_OWNER)) return TRUE;
    LONG ex = GetWindowLongW(h, GWL_EXSTYLE);
    if (ex & WS_EX_TOOLWINDOW) return TRUE;
    wchar_t cls[80];
    GetClassNameW(h, cls, 80);
    if (!wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW") || !wcsncmp(cls, L"GoldenGate", 10) ||
        !wcscmp(cls, L"Shell_TrayWnd") || !wcscmp(cls, L"Shell_SecondaryTrayWnd"))
        return TRUE;
    BOOL cloaked = FALSE;
    DwmGetWindowAttribute(h, 14 /*DWMWA_CLOAKED*/, &cloaked, sizeof(cloaked));
    if (cloaked) return TRUE;
    if (MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST) != s->mon) return TRUE;
    RECT wr, is;
    GetWindowRect(h, &wr);
    if (IntersectRect(&is, &wr, &s->dock)) { s->hit = true; return FALSE; }
    return TRUE;
}
bool Dock::Overlapped() {
    OverlapScan sc = {shownRect, home, false};
    sc.dock.top = shownRect.bottom - SlabPx();
    EnumWindows(OverlapCb, (LPARAM)&sc);
    return sc.hit;
}

// pointer pushed to the bottom edge within the dock's horizontal reach
bool Dock::CursorAtEdge() {
    POINT p;
    GetCursorPos(&p);
    MONITORINFO mi = {sizeof(mi)};
    if (!GetMonitorInfo(home, &mi)) return false;   // unplugged: about to be rebuilt
    if (p.y < mi.rcMonitor.bottom - (int)(2 * scale) || p.y >= mi.rcMonitor.bottom) return false;
    if (p.x < mi.rcMonitor.left || p.x >= mi.rcMonitor.right) return false;   // on a monitor beside it
    int reach = (int)(contentW * scale) / 2 + (int)(60 * scale);
    int cx = (shownRect.left + shownRect.right) / 2;
    return abs(p.x - cx) <= reach;
}

static double NowMs() {
    static LARGE_INTEGER f = {};
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return c.QuadPart * 1000.0 / f.QuadPart;
}
static void CALLBACK DockRevealTimer(HWND, UINT, UINT_PTR, DWORD) {
    if (g_dock) g_dock->RevealStep();
}

void Dock::SetRevealTarget(float t) {
    if (t == revealTarget && (revealTimer || reveal == t)) return;
    revealFrom = reveal;
    revealTarget = t;
    revealStart = NowMs();
    // full slide: 280ms up, 240ms down; a partial one takes its share
    revealDur = std::max(60.0, (t > reveal ? 280.0 : 240.0) * fabsf(t - reveal));
    if (!revealTimer) revealTimer = SetTimer(nullptr, 0, 10, DockRevealTimer);
}

void Dock::RevealStep() {
    double p = std::min(1.0, (NowMs() - revealStart) / revealDur);
    // ease-out cubic when appearing (fast start, gentle landing); ease-in-out
    // when hiding so it doesn't snap away
    double e = revealTarget > revealFrom ? 1 - pow(1 - p, 3)
                                         : (p < 0.5 ? 4 * p * p * p : 1 - pow(-2 * p + 2, 3) / 2);
    reveal = (float)(revealFrom + (revealTarget - revealFrom) * e);
    if (p >= 1) {
        reveal = revealTarget;
        if (revealTimer) { KillTimer(nullptr, revealTimer); revealTimer = 0; }
    }
    PositionWindow();
}

void Dock::IntelliTick() {
    // keep the auto-hidden Windows taskbar from revealing over the Dock at the
    // bottom edge: re-hide fast (every 30ms tick), not just every 300ms
    TaskbarKeepHidden();
    // clear stale magnification if the pointer left the Dock content (it can sit
    // in the fixed window's transparent side margins without a mouse message)
    if (hoverX >= 0) {
        POINT cp; GetCursorPos(&cp);
        RECT wr; GetWindowRect(hwnd, &wr);
        float left = (W() - contentW) / 2; if (left < 0) left = 0;
        int cL = wr.left + (int)(left * scale), cR = wr.left + (int)((left + contentW) * scale);
        if (cp.x < cL || cp.x > cR || cp.y < wr.top || cp.y > wr.bottom) { hoverX = -1; hot = -1; }
    }
    // ease magnification back to rest when not hovering
    if (hoverX < 0) {
        for (auto &it : items) if (fabsf(it.curSize - (float)base) > 0.5f) { Relayout(true); break; }
    }
    // a Dock menu or the Downloads stack is open: the pointer is on that, not the
    // Dock, but the Dock must stay up (like macOS) instead of sliding away
    // While the Dock is up, the whole area it occupies (its icons, the clear space
    // above them and the gap down to the screen edge) keeps it up. Mouse messages
    // alone can't do this: transparent pixels of a layered window don't get them,
    // so the gap below the Dock used to count as "left" and it started hiding.
    bool inZone = false;
    if (revealTarget > 0.5f) {
        POINT cp; GetCursorPos(&cp);
        MONITORINFO mi = {sizeof(mi)};
        GetMonitorInfo(home, &mi);
        int half = (int)(contentW * scale / 2) + (int)(10 * scale);
        int cx = (shownRect.left + shownRect.right) / 2;
        inZone = abs(cp.x - cx) <= half && cp.y >= shownRect.top && cp.y < mi.rcMonitor.bottom;
    }
    bool hovering = inZone || hot >= 0 || hoverX >= 0 || PopupMenuOpen() || DownloadsFanOpen() || WindowPreviewsOpen();
    bool show;
    if (CursorAtEdge() || hovering) show = true;
    else if (g_set.dockHide == 2) show = false;            // always auto-hide
    else if (g_set.dockHide == 1) {                        // intellihide
        // the EnumWindows overlap scan is expensive; run it ~4x/sec instead of
        // every 30ms tick (see PERFORMANCE_AUDIT.md, P1)
        DWORD now = GetTickCount();
        if (now - lastOverlapCheck >= 250) { lastOverlapped = Overlapped(); lastOverlapCheck = now; }
        show = !lastOverlapped;
    }
    else show = true;                                       // never hide
    // appear at once, but wait a moment before hiding, so brushing past the edge
    // or a quick overlap doesn't make it bob
    ULONGLONG now = GetTickCount64();
    if (show) hideSince = 0;
    else if (revealTarget > 0.5f) {
        if (!hideSince) hideSince = now;
        if (now - hideSince < 450) show = true;
    }
    SetRevealTarget(show ? 1.f : 0.f);
}

LRESULT Dock::OnMessage(UINT msg, WPARAM wp, LPARAM lp, bool &handled) {
    if (msg == WM_CAPTURECHANGED && dragIndex >= 0 && (HWND)lp != hwnd) {
        // something took the mouse mid-drag (a popup, Alt+Tab): keep the order
        // reached so far rather than snapping back
        EndDrag(true);
        handled = true;
        return 0;
    }
    if (msg == WM_NCHITTEST) {
        // let clicks in the empty side margins of the fixed-width window fall
        // through to whatever is beneath (see PERFORMANCE_AUDIT.md, P0)
        POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(hwnd, &p);
        float lx = p.x / scale;
        float left = (W() - contentW) / 2; if (left < 0) left = 0;
        if (lx < left || lx > left + contentW) { handled = true; return HTTRANSPARENT; }
    }
    return 0;
}

void Dock::OnPaint() {
    float w = W(), h = H();
    // content is centred within the fixed-width window; the side margins are
    // transparent (and click-through, see OnMessage)
    float left = (w - contentW) / 2;
    if (left < 0) left = 0;
    float slabH = (float)base + padY * 2;
    float slabTop = h - 1 - slabH;
    float baseline = h - 1 - padY;      // icon bottoms sit on this line
    D2D1_RECT_F slab = D2D1::RectF(left, slabTop, left + contentW, h - 1);
    const float rad = slabH / 2 * g_set.dockRound / 100.f;
    // the shadow goes around the glass, not under it: it would darken the glass, which
    // has to match the panel's
    for (int i = 1; i <= 3; i++) {
        float e = i - 0.5f;
        Stroke(D2D1::RectF(slab.left - e, slab.top - e, slab.right + e, slab.bottom + e), WithAlpha(g_pal.shadow, 0.07f * (4 - i)), rad + e, 1);
    }
    Fill(slab, GlassColor(), rad);
    Stroke(D2D1::RectF(slab.left + 0.5f, slab.top + 0.5f, slab.right - 0.5f, slab.bottom - 0.5f),
           GlassRim(), std::max(0.f, rad - 0.5f), 1);

    float x = left + padX;
    for (size_t i = 0; i < items.size(); i++) {
        auto &it = items[i];
        if (it.separatorBefore) {
            Line(x + 2, baseline - base * 0.68f, x + 2, baseline, g_pal.separator);
            x += 10;
        }
        float s = it.curSize;
        float iconY = baseline - s;
        float bounce = it.bounce > 0 ? sinf(it.bounce * 3.14159f) * 18 : 0;
        D2D1_RECT_F ir = D2D1::RectF(x, iconY - bounce, x + s, iconY + s - bounce);
        if (it.icon) Bitmap(NormalizeIcon(it.icon), ir);
        else { Fill(ir, g_pal.hover, s * 0.22f); Text(it.label.substr(0, 1), ir, g_pal.text, s * 0.4f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER); }
        if (it.running)
            Circle(x + s / 2, h - 1 - padY / 2, 2.2f, g_set.dockDotColor == 0 ? g_pal.textDim
                                         : g_set.dockDotColor == 1 ? g_pal.accent : Rgb(g_set.dockDotColor), true);
        x += s + gap;
    }
    // name tag above the hovered item (not while a menu or the window previews sit there)
    if (hot >= 0 && hot < (int)items.size() && hoverX >= 0 && !PopupMenuOpen() && !WindowPreviewsOpen()) {
        auto &it = items[hot];
        float cx = 0, acc = left + padX;
        for (int i = 0; i <= hot; i++) { if (items[i].separatorBefore) acc += 10; if (i == hot) cx = acc + items[i].curSize / 2; acc += items[i].curSize + gap; }
        float tw = TextWidth(it.label, 12.5f, DWRITE_FONT_WEIGHT_MEDIUM);
        float lx = cx - tw / 2 - 12, ly = std::max(1.f, baseline - it.curSize - 30);
        Fill(D2D1::RectF(lx, ly, lx + tw + 24, ly + 24), g_pal.panelStrong, 12);
        Stroke(D2D1::RectF(lx + 0.5f, ly + 0.5f, lx + tw + 23.5f, ly + 23.5f), g_pal.separator, 11.5f, 1);
        Text(it.label, D2D1::RectF(lx, ly, lx + tw + 24, ly + 24), g_pal.text, 12.5f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
}

int Dock::HitItem(float x) {
    float acc = padX;
    for (size_t i = 0; i < items.size(); i++) {
        if (items[i].separatorBefore) acc += 10;
        if (x >= acc - gap / 2 && x < acc + items[i].curSize + gap / 2) return (int)i;
        acc += items[i].curSize + gap;
    }
    return -1;
}

void Dock::OnMouse(UINT msg, float x, float y, WPARAM) {
    float left = (W() - contentW) / 2;
    if (left < 0) left = 0;
    float cx = x - left;               // content-space coordinate
    if (msg == WM_LBUTTONDOWN || msg == WM_RBUTTONDOWN) { CalendarHide(); ControlCenterHide(); }   // like any click outside

    if (msg == WM_LBUTTONDOWN) {
        int h = HitItem(cx);
        dragIndex = (h >= 0 && items[h].pinned) ? h : -1;   // only pinned icons reorder
        dragGrabX = cx;
        dragging = false;
        // keep every mouse message until the button is released: the Dock is a
        // layered window, so without capture the pointer drifting onto a
        // transparent pixel (just above the icons) sends the move and the
        // release to the window behind, and the drop is lost
        if (dragIndex >= 0) SetCapture(hwnd);
        hoverX = cx; hot = h; Relayout(true);
        return;
    }
    if (msg == WM_MOUSEMOVE) {
        hoverX = cx;
        if (dragIndex >= 0 && (GetKeyState(VK_LBUTTON) & 0x8000)) {
            if (!dragging && fabsf(cx - dragGrabX) > 8) dragging = true;
            if (dragging) {
                // step one slot at a time once the pointer passes the neighbour's
                // centre; neighbours are magnified to different sizes, so a plain
                // "which slot is under the pointer" test made the icon bounce
                while (dragIndex + 1 < (int)items.size() && items[dragIndex + 1].pinned && x > x_of(dragIndex + 1)) {
                    std::swap(items[dragIndex], items[dragIndex + 1]);
                    dragIndex++;
                }
                while (dragIndex > 0 && items[dragIndex - 1].pinned && x < x_of(dragIndex - 1)) {
                    std::swap(items[dragIndex], items[dragIndex - 1]);
                    dragIndex--;
                }
                hot = dragIndex;
                Relayout(true);
                return;
            }
        }
        hot = HitItem(cx);
        Relayout(true);
        return;
    }
    if (msg == WM_LBUTTONUP) {
        if (dragging) { EndDrag(true); return; }
        EndDrag(false);
        Activate(HitItem(cx), false);
        return;
    }
    if (msg == WM_RBUTTONUP) { Activate(HitItem(cx), true); return; }
}

// finish a press on a pinned icon: save the new order if it was dragged
void Dock::EndDrag(bool commit) {
    bool moved = dragging;
    dragging = false;
    dragIndex = -1;
    if (GetCapture() == hwnd) ReleaseCapture();   // sends WM_CAPTURECHANGED; state is already clear
    if (commit && moved) {
        std::vector<std::wstring> order;
        for (auto &it : items) if (it.pinned) order.push_back(it.id);
        g_set.pinned = order;
        SaveSettings();
    }
    if (moved) Rebuild();
}

void Dock::Activate(int i, bool rightClick) {
    if (i < 0 || i >= (int)items.size()) return;
    auto &it = items[i];
    if (it.id == L"::ggsettings") {
        if (!rightClick) { SettingsOpen(); return; }
        HWND w = it.windows.empty() ? nullptr : it.windows[0];
        std::vector<MenuItem> m;
        m.push_back({L"Show", L"", []() { SettingsOpen(); }});
        m.push_back(MenuItem::Sep());
        m.push_back({L"Close", L"", [w]() { if (IsWindow(w)) PostMessageW(w, WM_CLOSE, 0, 0); }});   // as its own close button
        RECT a; GetWindowRect(hwnd, &a);
        PopupMenuAbove(m, a.left + (int)(x_of(i) * scale), MenuBottom(a), hwnd);
        return;
    }
    if (it.id == L"::downloads") {
        if (!rightClick) { Downloads(); return; }
        // macOS-style stack options
        std::vector<MenuItem> m;
        MenuItem hdr; hdr.text = L"Display as"; hdr.header = true; m.push_back(hdr);
        const wchar_t *names[] = {L"Fan", L"Grid", L"Automatic"};
        for (int k = 0; k < 3; k++) {
            MenuItem mi; mi.text = names[k]; mi.checked = (g_set.dlStyle == k);
            mi.action = [k]() { g_set.dlStyle = k; SaveSettings(); };
            m.push_back(mi);
        }
        m.push_back(MenuItem::Sep());
        m.push_back({L"Open Downloads", L"", []() { ShellOpen(KnownFolder(FOLDERID_Downloads)); }});
        RECT a; GetWindowRect(hwnd, &a);
        PopupMenuAbove(m, a.left + (int)(x_of(i) * scale), MenuBottom(a), hwnd);
        return;
    }
    if (it.id == L"::trash") {
        if (rightClick) {
            std::vector<MenuItem> m = {
                {L"Open Recycle Bin", L"", []() { ShellOpen(L"shell:RecycleBinFolder"); }},
                {L"Empty Recycle Bin…", L"", []() { ShowConfirm(L"Empty Trash", L"Permanently delete everything in the Recycle Bin?", L"Empty",
                    []() {   // we already asked, so don't make Windows ask again
                        SHEmptyRecycleBinW(nullptr, nullptr, SHERB_NOCONFIRMATION);
                        if (g_dock) g_dock->Rebuild();
                    }); }},
            };
            RECT a; GetWindowRect(hwnd, &a);
            PopupMenuAbove(m, a.left + (int)(x_of(i) * scale), MenuBottom(a), hwnd);
        } else ShellOpen(L"shell:RecycleBinFolder");
        return;
    }
    if (rightClick) {
        std::vector<MenuItem> m;
        std::wstring id = it.id;
        bool pinned = it.pinned;
        std::vector<HWND> wins = it.windows;   // copies: the Dock may rebuild meanwhile
        MenuItem keep{pinned ? L"Remove from Dock" : L"Keep in Dock", L"", [id, pinned]() {
            if (pinned) g_set.pinned.erase(std::remove(g_set.pinned.begin(), g_set.pinned.end(), id), g_set.pinned.end());
            else g_set.pinned.push_back(id);
            SaveSettings();
            if (g_dock) g_dock->Rebuild();
        }};
        RECT a; GetWindowRect(hwnd, &a);
        if (it.running && !wins.empty()) {
            // live previews of its windows above the icon, with the app's actions under them
            m.push_back({L"New Window", L"", [id]() { LaunchApp(id); }});
            m.push_back({L"Show All Windows", L"", [wins]() { for (HWND w : wins) ActivateWindow(w); }});
            m.push_back(MenuItem::Sep());
            m.push_back(keep);
            m.push_back({L"Quit", L"", [wins]() { for (HWND w : wins) PostMessageW(w, WM_CLOSE, 0, 0); }});
            float slabTop = H() - ((float)base + padY * 2);
            ShowWindowPreviews(wins, m, it.icon, a.left + (int)(x_of(i) * scale), a.top + (int)((slabTop - 8) * scale));
            return;
        }
        m.push_back(keep);
        m.push_back({L"Open", L"", [id]() { LaunchApp(id); }});
        PopupMenuAbove(m, a.left + (int)(x_of(i) * scale), MenuBottom(a), hwnd);
        return;
    }
    // left click: focus if running (cycle windows), else launch with a bounce
    if (it.running && !it.windows.empty()) {
        HWND fg = GetForegroundWindow();
        HWND next = it.windows[0];
        for (size_t k = 0; k < it.windows.size(); k++)
            if (it.windows[k] == fg) { next = it.windows[(k + 1) % it.windows.size()]; break; }
        ActivateWindow(next);
    } else {
        LaunchApp(it.id);
        it.bounce = 0.001f;
    }
}

// the Dock's menus open just above the slab, like the window previews
int Dock::MenuBottom(const RECT &a) {
    float slabTop = H() - ((float)base + padY * 2);
    return a.top + (int)((slabTop - 8) * scale);
}

float Dock::x_of(int i) {
    float left = (W() - contentW) / 2;
    if (left < 0) left = 0;
    float acc = left + padX;
    for (int k = 0; k < i; k++) { if (items[k].separatorBefore) acc += 10; acc += items[k].curSize + gap; }
    return acc + items[i].curSize / 2;
}

void Dock::Downloads() {
    extern bool DownloadsFanDismiss();
    if (DownloadsFanDismiss()) return;   // second click closes the stack
    RECT a;
    GetWindowRect(hwnd, &a);
    RECT anchor = {a.left + (int)(x_of_downloads() * scale), a.top, a.left + (int)(x_of_downloads() * scale), a.top};
    extern void DownloadsFanShow(RECT, const std::vector<std::wstring> &);
    DownloadsFanShow(anchor, RecentDownloads(12));
}
float Dock::x_of_downloads() {
    for (size_t i = 0; i < items.size(); i++) if (items[i].id == L"::downloads") return x_of((int)i);
    return W() / 2;
}

// --------------------------------------------------- appbar reservation ---
// Reserve the bottom strip only when the Dock never hides; with intellihide or
// auto-hide the Dock floats so maximized windows get the full height.
static void ReserveDock(Dock *d, bool add, bool fresh = true) {
    APPBARDATA abd = {sizeof(abd)};
    abd.hWnd = d->hwnd;
    abd.uCallbackMessage = WM_GG_TRAY;
    if (!add) { SHAppBarMessage(ABM_REMOVE, &abd); return; }
    if (g_set.dockHide != 0) return;
    if (fresh) SHAppBarMessage(ABM_NEW, &abd);
    MONITORINFO mi = {sizeof(mi)};
    if (!GetMonitorInfo(d->home, &mi)) return;
    abd.uEdge = ABE_BOTTOM;
    abd.rc = mi.rcMonitor;
    // gap below the Dock, and above it unless the window gap gives that (see PlaceBar)
    int gaps = (int)((g_set.windowGap > 0 ? 1 : 2) * g_set.dockGap * d->scale);
    abd.rc.top = abd.rc.bottom - d->SlabPx() - gaps;
    SHAppBarMessage(ABM_QUERYPOS, &abd);
    abd.rc.top = abd.rc.bottom - d->SlabPx() - gaps;
    SHAppBarMessage(ABM_SETPOS, &abd);
}

void CALLBACK DockIntelliTimer(HWND, UINT, UINT_PTR, DWORD) {
    if (g_dock) g_dock->IntelliTick();
}

void DockStart() {
    if (g_dock || !g_set.dock) return;
    g_dock = new Dock();
    g_dock->baseSet = g_set.dockSize;
    g_dock->maxSet = g_set.dockMagnify ? g_set.dockMagnifySize : g_set.dockSize;
    MONITORINFO mi = {sizeof(mi)};
    HMONITOR pm = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    GetMonitorInfo(pm, &mi);
    g_dock->home = pm;   // the Dock stays on the main monitor
    RECT r = {mi.rcWork.left, mi.rcWork.bottom - 100, mi.rcWork.left + 400, mi.rcWork.bottom};
    g_dock->Create(Surface::Layered, L"GoldenGateDock", WS_EX_TOPMOST | WS_EX_NOACTIVATE, r, nullptr);
    // start hidden if auto-hide, else shown; intellihide decides each tick
    g_dock->reveal = g_dock->revealTarget = (g_set.dockHide == 2) ? 0.f : 1.f;
    g_dock->Rebuild();
    g_dockFsHidden = MonitorHasFullscreen(pm);   // don't flash over a full-screen app
    if (!g_dockFsHidden) g_dock->Show(true, false);
    SetWindowPos(g_dock->hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    ReserveDock(g_dock, true);
    WindowGapsApply();   // after the Dock, so it stacks inside it
    g_dock->intelliTimer = SetTimer(nullptr, 0, 30, DockIntelliTimer);
}

void DockStop() {
    if (!g_dock) return;
    if (g_dock->intelliTimer) KillTimer(nullptr, g_dock->intelliTimer);
    if (g_dock->revealTimer) KillTimer(nullptr, g_dock->revealTimer);
    ReserveDock(g_dock, false);
    g_dock->Destroy();
    delete g_dock;
    g_dock = nullptr;
}

void DockRetint() { if (g_dock) g_dock->Invalidate(); }

// the gap changed: move the Dock and resize its reserved strip in place (a restart
// removes and adds the strip, and every maximized window resizes twice)
void DockRelayout() {
    if (!g_dock) return;
    g_dock->Rebuild();
    ReserveDock(g_dock, true, false);
}

void DockRefresh() {
    if (g_dock) g_dock->Rebuild();
}

// Rebuild to pick up apps opened/closed without a foreground change, but not
// while the user is interacting (hovering, or a Dock menu is open).
void DockPeriodicRefresh() {
    if (!g_dock || !g_dock->hwnd) return;
    if (g_dock->hoverX >= 0 || PopupMenuOpen()) return;
    g_dock->Rebuild();
}

void DockReassert() {
    if (g_dock && g_dock->hwnd && !g_dockFsHidden)
        SetWindowPos(g_dock->hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

// like the panel: step aside for a full-screen app on the Dock's monitor
void DockFullscreenSync() {
    if (!g_dock || !g_dock->hwnd) { g_dockFsHidden = false; return; }
    bool fs = MonitorHasFullscreen(g_dock->home);
    // compare with the real visibility too: a Dock rebuilt during full screen
    // (display change, Explorer restart) starts visible
    if (fs == g_dockFsHidden && (!fs || !IsWindowVisible(g_dock->hwnd))) return;
    g_dockFsHidden = fs;
    if (fs) ShowWindow(g_dock->hwnd, SW_HIDE);
    else SetWindowPos(g_dock->hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

// ===================================================== window previews ======
// Right-clicking a running app shows each of its windows as a live preview above
// its icon, like Dash to Dock's preview menu (the dock MacTahoe pairs with on
// Linux): click a preview to switch to that window, x to close it, and the app's
// actions (New Window, Show All Windows, Keep in Dock, Quit) sit underneath.
// The previews are DWM thumbnails (documented; Mission Control uses them too), so
// they're live. A minimised window has no picture to show: it gets the app icon.
struct PreviewWin {
    HWND w;
    std::wstring title;
    HTHUMBNAIL thumb = nullptr;
    D2D1_RECT_F cell = {}, closeBtn = {};
};
struct WindowPreviews : Surface {
    std::vector<PreviewWin> wins;
    std::vector<MenuItem> actions;
    std::vector<D2D1_RECT_F> actionRects;
    IWICBitmapSource *icon = nullptr;
    int hot = -1;               // preview i; 1000+k action k; -2-i close button of i
    bool closing = false;
    int anchorX = 0, anchorBottom = 0;   // screen px: centre of the icon, top of the Dock
    void Layout();
    void Thumbs();
    void Close();
    void OnPaint() override;
    void OnMouse(UINT msg, float x, float y, WPARAM) override;
    void OnMouseLeave() override { if (hot != -1) { hot = -1; Invalidate(); } }
    void OnActivate(bool a) override { if (!a) Close(); }
    void OnKey(UINT vk) override { if (vk == VK_ESCAPE) Close(); }
};
static WindowPreviews *g_prev = nullptr;
static ULONGLONG g_prevClosedAt = 0;
static const float PV_CELL_W = 208, PV_THUMB_H = 120, PV_TITLE_H = 28, PV_PAD = 12, PV_GAP = 8, PV_ROW_H = 30;
static const int PV_COLS = 4, PV_MAX = 8;

bool WindowPreviewsOpen() { return g_prev != nullptr; }

void WindowPreviews::Layout() {
    int n = (int)wins.size(), cols = std::max(1, std::min(n, PV_COLS)), rows = (n + PV_COLS - 1) / PV_COLS;
    float w = std::max(PV_PAD * 2 + cols * PV_CELL_W + (cols - 1) * PV_GAP, 240.f);
    float y = PV_PAD;
    for (int i = 0; i < n; i++) {
        int r = i / PV_COLS, c = i % PV_COLS;
        int inRow = std::min(PV_COLS, n - r * PV_COLS);   // centre a short last row
        float rowW = inRow * PV_CELL_W + (inRow - 1) * PV_GAP, x0 = (w - rowW) / 2;
        float x = x0 + c * (PV_CELL_W + PV_GAP), cy = y + r * (PV_THUMB_H + PV_TITLE_H + PV_GAP);
        wins[i].cell = D2D1::RectF(x, cy, x + PV_CELL_W, cy + PV_THUMB_H + PV_TITLE_H);
        wins[i].closeBtn = D2D1::RectF(x + PV_CELL_W - 26, cy + 6, x + PV_CELL_W - 6, cy + 26);
    }
    y += rows * (PV_THUMB_H + PV_TITLE_H) + std::max(0, rows - 1) * PV_GAP + (n ? 8 : 0);
    actionRects.clear();
    for (auto &a : actions) {
        float rh = a.separator ? 9 : PV_ROW_H;
        actionRects.push_back(D2D1::RectF(6, y, w - 6, y + rh));
        y += rh;
    }
    float h = y + 6;
    HMONITOR mon = MonitorFromPoint(POINT{anchorX, anchorBottom}, MONITOR_DEFAULTTONEAREST);
    float sc = DpiScaleForMonitor(mon);
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfo(mon, &mi);
    int pw = (int)(w * sc + 0.5f), ph = (int)(h * sc + 0.5f), m = (int)(8 * sc);
    int x = std::max((int)mi.rcWork.left + m, std::min(anchorX - pw / 2, (int)mi.rcWork.right - pw - m));
    int top = std::max((int)mi.rcWork.top + m, anchorBottom - ph);
    RECT r = {x, top, x + pw, top + ph};
    if (!hwnd) Create(Surface::Glass, L"GoldenGateWindowPreviews", WS_EX_TOPMOST, r, nullptr, true);
    else Move(r);
}

// live thumbnails into each preview's picture area, keeping the window's shape
void WindowPreviews::Thumbs() {
    for (auto &p : wins) {
        if (IsIconic(p.w)) {   // minimised: nothing to show, the app icon stands in
            if (p.thumb) { DwmUnregisterThumbnail(p.thumb); p.thumb = nullptr; }
            continue;
        }
        if (!p.thumb && FAILED(DwmRegisterThumbnail(hwnd, p.w, &p.thumb))) { p.thumb = nullptr; continue; }
        SIZE src = {};
        DwmQueryThumbnailSourceSize(p.thumb, &src);
        float aw = PV_CELL_W - 16, ah = PV_THUMB_H - 12;
        float f = (src.cx > 0 && src.cy > 0) ? std::min(aw / src.cx, ah / src.cy) : 1.f;
        float tw = src.cx > 0 ? src.cx * f : aw, th = src.cy > 0 ? src.cy * f : ah;
        float cx = (p.cell.left + p.cell.right) / 2, cy = p.cell.top + 6 + ah / 2;
        DWM_THUMBNAIL_PROPERTIES tp = {};
        tp.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_OPACITY | DWM_TNP_SOURCECLIENTAREAONLY;
        tp.rcDestination = {(LONG)((cx - tw / 2) * scale), (LONG)((cy - th / 2) * scale),
                            (LONG)((cx + tw / 2) * scale), (LONG)((cy + th / 2) * scale)};
        tp.opacity = 255;
        tp.fVisible = TRUE;
        tp.fSourceClientAreaOnly = FALSE;
        DwmUpdateThumbnailProperties(p.thumb, &tp);
    }
}

void WindowPreviews::OnPaint() {
    float w = W(), h = H();
    Fill(D2D1::RectF(0, 0, w, h), g_pal.panel, 0);
    Fill(D2D1::RectF(0, 0, w, h), WithAlpha(g_pal.panelStrong, 0.3f), 0);
    for (int i = 0; i < (int)wins.size(); i++) {
        auto &p = wins[i];
        bool on = hot == i || hot == -2 - i;
        if (on) Fill(p.cell, g_pal.hover, 16);
        if (!p.thumb) {   // minimised (or no preview available): the app icon instead
            float s = 48, cx = (p.cell.left + p.cell.right) / 2, cy = p.cell.top + 6 + (PV_THUMB_H - 12) / 2;
            if (icon) Bitmap(NormalizeIcon(icon), D2D1::RectF(cx - s / 2, cy - s / 2 - 8, cx + s / 2, cy + s / 2 - 8));
            if (IsIconic(p.w))
                Text(L"Minimised", D2D1::RectF(p.cell.left, cy + 20, p.cell.right, cy + 38),
                     g_pal.textDim, 11, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        Text(p.title.empty() ? L"(untitled)" : p.title,
             D2D1::RectF(p.cell.left + 8, p.cell.bottom - PV_TITLE_H, p.cell.right - 8, p.cell.bottom - 4),
             g_pal.text, 12, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
        if (on) {   // close button, top-right of the preview
            D2D1_RECT_F c = p.closeBtn;
            float cx = (c.left + c.right) / 2, cy = (c.top + c.bottom) / 2;
            Circle(cx, cy, 10, hot == -2 - i ? Rgb(0xE81123) : WithAlpha(g_pal.panelStrong, 0.95f), true);
            Text(L"", c, hot == -2 - i ? Rgb(0xFFFFFF) : g_pal.text, 9, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, true);
        }
    }
    if (!wins.empty() && !actionRects.empty()) {
        float ly = actionRects[0].top - 4;
        Line(PV_PAD, ly, w - PV_PAD, ly, g_pal.separator);
    }
    for (int k = 0; k < (int)actions.size(); k++) {
        D2D1_RECT_F r = actionRects[k];
        if (actions[k].separator) { Line(PV_PAD, (r.top + r.bottom) / 2, w - PV_PAD, (r.top + r.bottom) / 2, g_pal.separator); continue; }
        if (hot == 1000 + k) Pill(r, g_pal.accent);
        Text(actions[k].text, D2D1::RectF(r.left + 16, r.top, r.right - 16, r.bottom),
             hot == 1000 + k ? g_pal.accentText : g_pal.text, 13);
    }
}

void WindowPreviews::OnMouse(UINT msg, float x, float y, WPARAM) {
    auto in = [&](D2D1_RECT_F r) { return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom; };
    int nh = -1;
    for (int i = 0; i < (int)wins.size() && nh == -1; i++) {
        if (in(wins[i].closeBtn)) nh = -2 - i;
        else if (in(wins[i].cell)) nh = i;
    }
    for (int k = 0; k < (int)actions.size() && nh == -1; k++)
        if (!actions[k].separator && in(actionRects[k])) nh = 1000 + k;
    if (nh != hot) { hot = nh; Invalidate(); }
    if (msg != WM_LBUTTONUP || nh == -1) return;
    if (nh >= 1000) {   // an action: run it after closing
        auto act = actions[nh - 1000].action;
        Close();
        if (act) act();
    } else if (nh >= 0) {   // a preview: switch to that window
        HWND w = wins[nh].w;
        Close();
        ActivateWindow(w);
    } else {   // close that window, keep the rest
        int i = -2 - nh;
        PostMessageW(wins[i].w, WM_CLOSE, 0, 0);
        if (wins[i].thumb) DwmUnregisterThumbnail(wins[i].thumb);
        wins.erase(wins.begin() + i);
        hot = -1;
        if (wins.empty()) { Close(); return; }
        Layout();
        Thumbs();
        Invalidate();
    }
}

void WindowPreviews::Close() {
    if (closing) return;
    closing = true;   // hiding re-enters through OnActivate
    for (auto &p : wins) if (p.thumb) DwmUnregisterThumbnail(p.thumb);
    wins.clear();
    Destroy();
    g_prev = nullptr;
    g_prevClosedAt = GetTickCount64();
    delete this;
}

void ShowWindowPreviews(const std::vector<HWND> &windows, std::vector<MenuItem> actions, IWICBitmapSource *icon,
                        int anchorX, int anchorBottom) {
    if (g_prev) { g_prev->Close(); return; }   // right-click again closes it
    if (GetTickCount64() - g_prevClosedAt < 300) return;   // ...or this click just closed it
    g_prev = new WindowPreviews();
    for (HWND w : windows) {
        if (!IsWindow(w) || (int)g_prev->wins.size() >= PV_MAX) continue;
        PreviewWin p;
        p.w = w;
        int n = GetWindowTextLengthW(w);
        std::wstring t(n + 1, 0);
        GetWindowTextW(w, &t[0], n + 1);
        t.resize(n);
        p.title = t;
        g_prev->wins.push_back(p);
    }
    g_prev->actions = std::move(actions);
    g_prev->icon = icon;
    g_prev->anchorX = anchorX;
    g_prev->anchorBottom = anchorBottom;
    g_prev->Layout();
    g_prev->Show(true, true);
    ForceForeground(g_prev->hwnd);
    g_prev->Thumbs();
    g_prev->Invalidate();
}
