// Golden Gate for Windows 11 - shared declarations.
// A macOS-style desktop layer (menu bar, Dock, Control Center, Mission
// Control, Launchpad, Spotlight...) that runs next to Explorer and uses only
// documented Windows APIs: nothing is injected into other processes and no
// system file is changed.
#pragma once
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <propkey.h>
#include <propvarutil.h>
#include <dwmapi.h>
#include <d2d1.h>
#include <d2d1helper.h>
#include <dwrite.h>
#include <wincodec.h>
#include <string>
#include <vector>
#include <map>
#include <set>
#include <functional>
#include <memory>
#include <algorithm>
#include <cmath>

// ---------------------------------------------------------------- basics ---
template <class T> void SafeRelease(T *&p) { if (p) { p->Release(); p = nullptr; } }

extern HINSTANCE g_inst;
extern std::wstring g_dir;          // folder of GoldenGate.exe (the install folder)
extern std::wstring g_dataDir;      // %APPDATA%\GoldenGate

std::wstring Utf8ToWide(const std::string &s);
std::string WideToUtf8(const std::wstring &s);
std::wstring Lower(std::wstring s);
std::wstring FileNameOf(const std::wstring &path);
std::wstring JoinPath(const std::wstring &a, const std::wstring &b);
bool FileExists(const std::wstring &p);
std::wstring KnownFolder(REFKNOWNFOLDERID id);
float DpiScaleFor(HWND hwnd);
float DpiScaleForMonitor(HMONITOR mon);
void ShellOpen(const std::wstring &target, const std::wstring &args = L"");
void Log(const wchar_t *fmt, ...);

// registry helpers (HKCU unless stated)
bool RegGetDword(HKEY root, const wchar_t *key, const wchar_t *name, DWORD &out);
bool RegSetDword(HKEY root, const wchar_t *key, const wchar_t *name, DWORD v);
bool RegGetString(HKEY root, const wchar_t *key, const wchar_t *name, std::wstring &out);
bool RegSetString(HKEY root, const wchar_t *key, const wchar_t *name, const std::wstring &v, DWORD type = REG_SZ);
bool RegSetBinary(HKEY root, const wchar_t *key, const wchar_t *name, const void *data, DWORD size);

// ------------------------------------------------------------ settings ---
struct Settings {
    int style = 2;              // 0 light, 1 dark, 2 automatic (by time of day)
    int lightHour = 7, darkHour = 19;
    unsigned accent = 0x3478F6; // RGB
    std::wstring cursor = L"Bibata-Modern-Classic-Regular";
    int cursorSize = 32;        // px: 32, 48, 64 or 96 (sizes every Bibata file has art for)
    bool applyCursors = true, applyWallpaper = true, applyAccent = true;
    // menu bar / panel
    bool menubar = true, clock24 = false, clockSeconds = false, clockDate = true, clockCenter = true;
    bool showBattery = true;
    int panelHeight = 26;    // logical px
    // one gap for everything (Settings: Gap): the panel's and the Dock's distance from the
    // screen edges and, with gapWindows, maximized windows' distance from the edges, the
    // panel and the Dock. panelGap, dockGap and windowGap follow it (GapSync).
    int gap = 6;             // logical px, even, 0..24; 0 = attached to the screen edges
    bool gapWindows = false;
    int panelGap = 6;        // = gap
    int panelRound = 0;      // corners: 0 square .. 100 a full pill
    int panelSpacing = 16;   // logical px between the panel's items
    int panelText = 100;     // text and icon size, %
    int panelGlass = 45;     // 0 = clearest glass, 100 = solid (opacity)
    int panelTint = 15;      // 0 = neutral grey glass, 100 = strongly accent-tinted
    int glassPreset = 1;     // 0 Clear, 1 Balanced, 2 Tinted (quick presets), 3 Solid
    int ncRound = 18;        // Notification Center's corners, logical px (its cards: 2 less)
    unsigned solidColor = 0; // for Solid: 0 the theme's grey, 1 the accent, else 0xRRGGBB
    // dock
    bool dock = true, dockMagnify = true, dockAutohide = false, dockReserve = true;
    // how the Dock hides: 0 never (reserves space), 1 intellihide (hides only
    // when a window overlaps it, like macOS/Dash-to-Dock), 2 always auto-hide
    int dockHide = 1;
    int dockSize = 52, dockMagnifySize = 84;
    int dockRound = 100;     // corners: 0 square .. 100 a full pill
    int dockGap = 6;         // = gap
    int windowGap = 0;       // = gap with gapWindows, else 0 (see WindowGapsApply)
    int windowCorners = 0;   // other apps' window corners: 0 Windows default, 1 square, 2 small round, 3 round
    bool fillMaximized = true;   // with small/round corners, maximized windows fill the space instead (see WindowCornersApply)
    int dockSpacing = 6;     // logical px between icons
    unsigned dockDotColor = 0;   // running dot: 0 automatic grey, 1 accent, else RGB
    int dlStyle = 0;            // Downloads stack: 0 fan, 1 grid, 2 automatic
    int iconStyle = 0;          // app icons: 0 original (as the taskbar shows), 1 macOS-style set
    std::vector<std::wstring> pinned;   // AppsFolder parsing names
    // features
    bool missionControl = true, hotCorner = true, switcher = false, spotlight = true;
    bool launchpad = true, clipboard = true, shakeFind = true, caffeine = false;
    // Windows taskbar: 0 leave as is, 1 auto-hide, 2 hide completely
    int taskbar = 2;
    bool startAtLogin = true;
};
extern Settings g_set;
inline float PanelBottom() { return (float)(g_set.panelGap + g_set.panelHeight); }   // from the top of the monitor, logical px
void LoadSettings();
void AutostartSync();   // start at login: per-user sign-in task (Run key fallback)
void SaveSettings();

// ---------------------------------------------------------------- theme ---
struct Palette {
    bool dark;
    D2D1_COLOR_F text, textDim, textFaint, panel, panelStrong, hover, separator, accent, accentText, shadow;
};
extern Palette g_pal;
bool IsDarkNow();                     // what the theme engine wants right now
void ThemeApply(bool force = false);  // apply style, wallpaper, accent, cursors
void ThemeApplyCursors();
void ThemeRestoreAll();               // put back what Windows had before Golden Gate
void ThemeBackupOnce();
void UpdatePalette();

// ------------------------------------------------------------ graphics ---
extern ID2D1Factory *g_d2d;
extern IDWriteFactory *g_dw;
extern IWICImagingFactory *g_wic;
extern std::wstring g_font;           // UI font family ("Inter" or "Segoe UI Variable Text")
extern std::wstring g_iconFont;       // "Segoe Fluent Icons" or "Segoe MDL2 Assets"
bool GfxInit();
// real translucent acrylic blur (wallpaper/content behind shows through), tuned
// by an ABGR tint whose alpha sets how glassy it is. Used for the menu bar and
// the popup panels so they read as glass, not a solid bar.
void EnableAcrylic(HWND hwnd, unsigned abgrTint);
// the glass of the panel, the Dock and Notification Center: one colour, from the
// Opacity and Tint settings, and one bright rim
D2D1_COLOR_F GlassColor();
D2D1_COLOR_F GlassRim();
IDWriteTextFormat *Font(float size, DWRITE_FONT_WEIGHT w = DWRITE_FONT_WEIGHT_NORMAL,
                        DWRITE_TEXT_ALIGNMENT a = DWRITE_TEXT_ALIGNMENT_LEADING, bool icon = false);
float TextWidth(const std::wstring &s, float size, DWRITE_FONT_WEIGHT w = DWRITE_FONT_WEIGHT_NORMAL, bool icon = false);
float TextHeight(const std::wstring &s, float size, float maxWidth, DWRITE_FONT_WEIGHT w = DWRITE_FONT_WEIGHT_NORMAL);
D2D1_COLOR_F Rgb(unsigned rgb, float a = 1.f);
D2D1_COLOR_F WithAlpha(D2D1_COLOR_F c, float a);
D2D1_COLOR_F Mix(D2D1_COLOR_F a, D2D1_COLOR_F b, float t);
IWICBitmapSource *LoadWicFile(const std::wstring &path);
IWICBitmapSource *WicFromHBitmap(HBITMAP hb);
IWICBitmapSource *WicFromHIcon(HICON hi);
IWICBitmapSource *NormalizeIcon(IWICBitmapSource *src);   // cached: same optical size for every icon

// A top-level window drawn with Direct2D.
//  - Glass: Windows 11 acrylic backdrop behind our drawing (menu bar, menus,
//    Control Center, Mission Control, settings). Falls back to a tinted fill.
//  - Layered: per-pixel transparent window (Dock, cursor finder, Downloads fan).
class Surface {
public:
    enum Kind { Glass, Layered };
    virtual ~Surface();
    bool Create(Kind kind, const wchar_t *title, DWORD exStyle, RECT r, HWND owner = nullptr, bool roundCorners = true);
    void Destroy();
    void Invalidate();
    void Move(RECT r);
    void Show(bool show, bool activate = false);
    bool Visible() const { return hwnd && IsWindowVisible(hwnd); }
    HWND hwnd = nullptr;
    float scale = 1.f;          // DPI scale (1.0 = 96 DPI)
    HMONITOR home = nullptr;    // set: belongs to this monitor, wherever the window is (panels, Dock)
    int width = 0, height = 0;  // pixels
    Kind kind = Glass;
    bool glassOk = false;
    // drawing in DIPs (logical pixels, divided by scale)
    ID2D1RenderTarget *rt = nullptr;
    ID2D1SolidColorBrush *brush = nullptr;
    void Fill(D2D1_RECT_F r, D2D1_COLOR_F c, float radius = 0);
    void Pill(D2D1_RECT_F r, D2D1_COLOR_F c) { Fill(r, c, std::min(r.right - r.left, r.bottom - r.top) / 2); }   // hover marks, buttons
    void Stroke(D2D1_RECT_F r, D2D1_COLOR_F c, float radius = 0, float w = 1.f);
    void Text(const std::wstring &s, D2D1_RECT_F r, D2D1_COLOR_F c, float size,
              DWRITE_FONT_WEIGHT w = DWRITE_FONT_WEIGHT_NORMAL,
              DWRITE_TEXT_ALIGNMENT a = DWRITE_TEXT_ALIGNMENT_LEADING, bool icon = false);
    // a symbol drawn so that its ink (not its font box) fits a size x size square
    // around cx, cy; ref: take the size and place from this symbol instead
    void Icon(wchar_t glyph, float cx, float cy, float size, D2D1_COLOR_F c, wchar_t ref = 0);
    void TextWrap(const std::wstring &s, D2D1_RECT_F r, D2D1_COLOR_F c, float size, bool centre = false);   // wraps onto more lines
    void Line(float x1, float y1, float x2, float y2, D2D1_COLOR_F c, float w = 1.f);
    void Circle(float cx, float cy, float r, D2D1_COLOR_F c, bool fill = true, float w = 1.f);
    void Bitmap(IWICBitmapSource *src, D2D1_RECT_F r, float opacity = 1.f);
    float W() const { return width / scale; }
    float H() const { return height / scale; }
protected:
    virtual void OnPaint() = 0;
    virtual LRESULT OnMessage(UINT msg, WPARAM wp, LPARAM lp, bool &handled) { handled = false; return 0; }
    virtual void OnMouse(UINT msg, float x, float y, WPARAM wp) {}
    virtual void OnMouseLeave() {}
    virtual void OnKey(UINT vk) {}
    virtual void OnActivate(bool active) {}
    void Render();
    // D2D bitmaps per (source image, pre-scaled pixel size bucket)
    std::map<std::pair<IWICBitmapSource *, int>, ID2D1Bitmap *> bmpCache;
private:
    static LRESULT CALLBACK Proc(HWND, UINT, WPARAM, LPARAM);
    void MakeTarget();
    void DropTarget();
    bool tracking = false;
    HDC memDC = nullptr;
    HBITMAP dib = nullptr;
};

// ---------------------------------------------------------------- apps ---
struct AppEntry {
    std::wstring id;        // AppsFolder parsing name (AUMID or path)
    std::wstring name;      // display name
    std::wstring exe;       // target exe (desktop apps), lower-case
    std::wstring target;    // full path of that exe, when known
    std::wstring aumid;     // lower-case
    PIDLIST_ABSOLUTE pidl = nullptr;   // the Start-menu item itself (icon + launch), owned by the app list
};
std::vector<AppEntry> &AllApps(bool refresh = false);
void AppsRefreshAsync(DWORD minAgeMs = 10000);   // re-read the app list off the UI thread
bool AppsSwap(LPARAM lp);                        // WM_GG_APPS: take the new list; true if it changed
bool InvokeAppVerb(const std::wstring &id, const wchar_t *verb);   // e.g. "runas"
const AppEntry *FindApp(const std::wstring &id);
const AppEntry *FindAppForWindow(const std::wstring &aumid, const std::wstring &exe);   // app ID wins over exe
std::wstring CanonicalAppId(const std::wstring &id);   // bare "app.exe" pins -> their Start-menu id
void LaunchApp(const std::wstring &id);
// cached. bundledFallback=false leaves it null when the shell has no icon, so a
// running app can try its real window icon before the bundled set.
IWICBitmapSource *AppIcon(const std::wstring &id, int size = 128, bool bundledFallback = true);
IWICBitmapSource *IconForExe(const std::wstring &exe, const std::wstring &aumid, int size = 128);
IWICBitmapSource *ThemedIcon(const std::wstring &key);                // assets/icons/<key>.png
IWICBitmapSource *ShellItemIcon(const std::wstring &parseName, int size = 128);   // file path or shell:AppsFolder\id
IWICBitmapSource *ExeNativeIcon(const std::wstring &exePath);   // an exe's own large icon when the shell won't use it

struct WinInfo { HWND hwnd; std::wstring title, exe, aumid; DWORD pid; };
std::vector<WinInfo> ListAppWindows(HMONITOR onlyOn = nullptr);
bool IsAppWindow(HWND h);
bool MonitorHasFullscreen(HMONITOR mon);   // the top app window on that monitor is full screen
std::wstring WindowExe(HWND h, DWORD *pidOut = nullptr);
std::wstring WindowAumid(HWND h);
HWND RealAppWindow(HWND h);           // for ApplicationFrameHost (Store apps), the app inside
std::wstring AppNameFor(HWND h);
void ActivateWindow(HWND h);
void SendKeys(std::initializer_list<WORD> keys);
void ForceForeground(HWND h);   // focus one of our windows even when Windows' focus lock would refuse

// -------------------------------------------------------------- modules ---
// the space between maximized windows and the panel, the Dock and the screen edges
void WindowGapsApply();  void WindowGapsStop();
void GapSync();          // panelGap, dockGap, windowGap from gap
void GapApply();         // after gap or gapWindows changed: re-place the panel, the Dock and the window gap
void WindowCornersApply();  void WindowCornersStop();
void WindowFillRefit();   // the space for windows changed: filled windows follow
void MenuBarStart();   void MenuBarStop();   void MenuBarRefresh();   void MenuBarReassert();   void MenuBarRetint();
void MenuBarRelayout();   // height or gap changed
void MenuBarReshape();    // corners, spacing or text size changed
void MenuBarStatus();     // volume / network icons: read their state again
void DockStart();      void DockStop();      void DockRefresh();      void DockReassert();      void DockPeriodicRefresh();   void DockRetint();   void DockRelayout();
void MenuBarFullscreenSync();   void DockFullscreenSync();   // step aside for a full-screen app
void TaskbarKeepHidden();
void ControlCenterToggle(RECT anchor);   void ControlCenterHide();
void CalendarToggle(RECT anchor);        void CalendarHide();   // Notification Center, from the clock
int VolumeLevel();                        // 0..100, -1 muted
int NetworkKind();                        // 0 offline, 1 Wi-Fi, 2 wired
void VolumeNudge(int steps);              // +/- 2% per step
void OpenWindowsFlyout(int which);       // 0 sound output, 1 Wi-Fi: Windows' own popup, under the panel
void FlyoutWatch();                       // keep Windows' Quick Settings popup under the panel while it's open
void FlyoutHooksStart(); void FlyoutHooksStop();   // place that popup the moment it's shown
void MissionControlToggle();
// marks the keys Golden Gate sends itself, so its own keyboard hook leaves them alone
const ULONG_PTR GG_KEY_TAG = 0x47474B59;
bool SwitcherKey(const KBDLLHOOKSTRUCT *k, bool down);   // Alt+Tab; true: keep the key from Windows
void LaunchpadToggle();
void SpotlightToggle();
void SpotlightAppsChanged();   // the app list was re-read: redo an open search
void ClipboardStart(); void ClipboardStop(); void ClipboardShow(RECT anchor);
void CaffeineSet(bool on);
void ShakeTimerTick();
void PointerGrowStop();   // put the arrow back if a shake left it enlarged
void MenuBarTrack();   // per-monitor panels: rebuild any whose top app changed
void HotCornersTick();
void TaskbarApply();   void TaskbarRestore();
void SettingsOpen();
void RestartApp();   // start a fresh copy that takes over from this one
HWND SettingsHwnd();
void ShowConfirm(const std::wstring &title, const std::wstring &body, const std::wstring &okText, std::function<void()> ok);
void ShowAbout();

// popup menus drawn in the Golden Gate style
struct MenuItem {
    std::wstring text, shortcut;
    std::function<void()> action;
    std::vector<MenuItem> sub;
    bool separator = false, disabled = false, checked = false, header = false;
    static MenuItem Sep() { MenuItem m; m.separator = true; return m; }
};
void PopupMenu(std::vector<MenuItem> items, int x, int y, HWND owner = nullptr, float minWidth = 0);
void PopupMenuAbove(std::vector<MenuItem> items, int cx, int bottom, HWND owner = nullptr);   // centred on cx, ending at bottom (the Dock's menus)
// Windows' own right-click menu for an app (Open, Run as administrator, Open file
// location, Uninstall...); `before` runs just before the chosen command
std::vector<MenuItem> AppShellMenu(const std::wstring &id, std::function<void()> before = nullptr);
void ClosePopupMenus();
bool PopupMenuOpen();
// Dock right-click on a running app: live previews of its windows + its actions
void ShowWindowPreviews(const std::vector<HWND> &windows, std::vector<MenuItem> actions, IWICBitmapSource *icon,
                        int anchorX, int anchorBottom);
bool WindowPreviewsOpen();

// Windows' notifications, read in the background (notifications.cpp)
struct NoteInfo { UINT32 id; std::wstring aumid, app, title, body; ULONGLONG time; };   // time: FILETIME, UTC
struct NoteList {
    enum { Unspecified, Allowed, Denied };
    int access = Unspecified;
    bool ok = false;                // the list was read
    std::vector<NoteInfo> items;    // newest first
};
bool NotesFetch(HWND to);           // answers with WM_GG_NOTES
void NotesRemove(const std::vector<UINT32> &ids);

// messages and hotkeys
#define WM_GG_TRAY        (WM_APP + 1)
#define WM_GG_THEME       (WM_APP + 2)
#define WM_GG_REFRESH     (WM_APP + 3)
#define WM_GG_APPS        (WM_APP + 4)   // lParam: new app list from a background refresh
#define WM_GG_LAYOUT      (WM_APP + 6)   // monitors, resolution or scale may have changed
#define WM_GG_NOTES       (WM_APP + 5)   // lParam: NoteList *, owned by the receiver
enum { HK_MISSION = 1, HK_SWITCH, HK_SPOTLIGHT, HK_LAUNCHPAD };
extern HWND g_main;                  // hidden message window
extern UINT g_msgTaskbarCreated;
