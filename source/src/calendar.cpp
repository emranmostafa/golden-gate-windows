// Clicking the clock opens this: Notification Center. A sheet of glass drops down from
// under the panel, in the middle of that monitor and as tall as what's on it (it
// scrolls once that's more than the screen has room for), with the cards on it: Windows'
// own notifications first (newest on top, stacked per app), then the widgets: today's
// date, an analog clock and the month.
//
// It's a layered window, so corners are smooth at any radius and it can have a real
// shadow. Such a window can't have the DWM blur, so the glass is a blurred picture of
// what's behind, taken just before the panel opens.
#include "common.h"

static const float COL = 344, PAD = 14;                // the column of cards, and the glass around it
static const float SHADOW = 24;                        // room for its shadow
static const float SPILL = SHADOW + PAD, TOP = 8;
static const float CGAP = 12;                          // between cards
// corners, from Settings; buttons are pills
static float R_PANEL() { return (float)g_set.ncRound; }
static float R_CARD() { return std::max(0.f, g_set.ncRound - 2.f); }
static const unsigned RED_L = 0xFF3B30, RED_D = 0xFF453A, ORANGE = 0xFF9500;   // calendar red, second hand

static const wchar_t *MONTHS[] = {L"January", L"February", L"March", L"April", L"May", L"June",
                                  L"July", L"August", L"September", L"October", L"November", L"December"};
static const wchar_t *DAYS[] = {L"Sunday", L"Monday", L"Tuesday", L"Wednesday", L"Thursday", L"Friday", L"Saturday"};

struct NotifCenter : Surface {
    enum { T_ANIM = 1, T_TICK = 2 };
    enum Act { A_OPEN, A_EXPAND, A_COLLAPSE, A_CLEAR, A_CLEARALL, A_PREV, A_NEXT, A_TODAY, A_SETTINGS, A_ACCESS, A_EXPANDALL, A_COLLAPSEALL };
    struct Hit { D2D1_RECT_F r; Act act; int group, note; };
    struct Group { std::wstring key; std::vector<NoteInfo> notes; };

    int month = 0, year = 0;         // month shown in the calendar widget
    std::vector<Group> groups;
    std::set<std::wstring> expanded; // app stacks opened out
    bool allOpen = false;            // several apps' notifications: one stack until it's opened
    std::set<UINT32> removed;        // cleared here, until Windows' list agrees
    int access = NoteList::Allowed;
    bool loaded = false, fetching = false, demo = false;
    std::vector<Hit> hits;
    int hotGroup = -1, hotNote = -1; // card under the pointer (shows its x)
    float scroll = 0, contentH = 0;  // contentH: all the cards, as last laid out
    // slide
    bool opening = false, closing = false, waiting = false;
    ULONGLONG t0 = 0;
    float slide = 1;                 // 0 in place, 1 fully up behind the panel
    int ticks = 0;
    // blurred backdrop
    std::vector<DWORD> back;
    int backW = 0, backH = 0;
    static const int DS = 6;
    ID2D1BitmapBrush *glass = nullptr;
    ID2D1StrokeStyle *roundCap = nullptr;

    void Open(RECT r);
    void Close();
    void StartSlide();
    void Capture(RECT r);
    void SetNotes(std::vector<NoteInfo> items);
    void Remove(int g, int n);
    void Fetch() { if (!demo && !fetching) fetching = NotesFetch(hwnd); }

    void OnPaint() override;
    void OnMouse(UINT msg, float x, float y, WPARAM wp) override;
    void OnMouseLeave() override { if (hotGroup != -1) { hotGroup = hotNote = -1; Invalidate(); } }
    void OnActivate(bool a) override { if (!a) Close(); }
    void OnKey(UINT vk) override { if (vk == VK_ESCAPE) Close(); }
    LRESULT OnMessage(UINT msg, WPARAM wp, LPARAM lp, bool &handled) override;

    // as tall as the cards, up to the room there is (the window reaches the bottom of
    // the screen; below the glass it's clear, and clicks there go through)
    float Room() { return H() - TOP - SHADOW; }
    float PanelH() { return contentH > 0 ? std::min(Room(), contentH + PAD * 2) : Room(); }
    float MaxScroll() { return std::max(0.f, contentH + PAD * 2 - PanelH()); }
    float Drop() { return -slide * (PanelH() + TOP + SHADOW); }   // how far up it still is
    D2D1_RECT_F PanelRect() { float y = TOP + Drop(); return D2D1::RectF(SPILL - PAD, y, SPILL + COL + PAD, y + PanelH()); }
    void Panel(D2D1_RECT_F r);
    void Card(D2D1_RECT_F r, float rad);
    float NoteHeight(const NoteInfo &n);
    void NoteCard(const NoteInfo &n, D2D1_RECT_F r, int g, int i, Act act);
    void Pill(D2D1_RECT_F r, const std::wstring &text, Act act, int g, bool icon = false);
    float DrawNotes(float x, float y);
    void DrawDate(D2D1_RECT_F r, const SYSTEMTIME &now);
    void DrawClock(D2D1_RECT_F r, const SYSTEMTIME &now);
    float DrawMonth(float x, float y, const SYSTEMTIME &now);
    void Para(const std::wstring &s, D2D1_RECT_F r, D2D1_COLOR_F c, float size);
    void Hand(float cx, float cy, float deg, float from, float to, float w, D2D1_COLOR_F c);
    D2D1_COLOR_F Red() { return Rgb(g_pal.dark ? RED_D : RED_L); }
};
static NotifCenter *g_nc = nullptr;

static bool Leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
static int DaysInMonth(int m, int y) {
    static const int d[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return m == 1 && Leap(y) ? 29 : d[m];
}

// first day of the week from Windows' region settings, 0 = Sunday
static int FirstWeekday() {
    DWORD v = 6;   // Windows counts from Monday = 0
    GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IFIRSTDAYOFWEEK | LOCALE_RETURN_NUMBER, (LPWSTR)&v,
                    sizeof(v) / sizeof(wchar_t));
    return (int)((v + 1) % 7);
}

// ISO week number: the one this week's Thursday falls in
static int WeekNumber(const SYSTEMTIME &t) {
    int yday = t.wDay;
    for (int m = 0; m < t.wMonth - 1; m++) yday += DaysInMonth(m, t.wYear);
    int thu = yday + 4 - (t.wDayOfWeek ? t.wDayOfWeek : 7);
    int len = Leap(t.wYear) ? 366 : 365;
    if (thu < 1) thu += Leap(t.wYear - 1) ? 366 : 365;
    else if (thu > len) thu -= len;
    return (thu - 1) / 7 + 1;
}

static std::wstring ClockText(const SYSTEMTIME &t) {
    wchar_t s[32];
    if (g_set.clock24) swprintf(s, 32, L"%d:%02d", t.wHour, t.wMinute);
    else swprintf(s, 32, L"%d:%02d %ls", t.wHour % 12 ? t.wHour % 12 : 12, t.wMinute, t.wHour < 12 ? L"AM" : L"PM");
    return s;
}

static ULONGLONG Ticks(const FILETIME &f) { return ((ULONGLONG)f.dwHighDateTime << 32) | f.dwLowDateTime; }

// "now", "5m ago", "2h ago", "Yesterday, 8:44 PM", "Sat 8:44 PM", "3 Dec"
static std::wstring WhenText(ULONGLONG when) {
    FILETIME nf;
    GetSystemTimeAsFileTime(&nf);
    ULONGLONG now = Ticks(nf);
    int min = now > when ? (int)((now - when) / 600000000ULL) : 0;
    if (min < 1) return L"now";
    if (min < 60) return std::to_wstring(min) + L"m ago";
    FILETIME f = {(DWORD)when, (DWORD)(when >> 32)}, lf, ln;
    SYSTEMTIME ut, t, n;
    FileTimeToSystemTime(&f, &ut);
    SystemTimeToTzSpecificLocalTime(nullptr, &ut, &t);
    GetLocalTime(&n);
    SystemTimeToFileTime(&t, &lf);
    SystemTimeToFileTime(&n, &ln);
    const ULONGLONG day = 864000000000ULL;
    int days = (int)(Ticks(ln) / day) - (int)(Ticks(lf) / day);
    if (days <= 0 || min < 360) return std::to_wstring(min / 60) + L"h ago";
    if (days == 1) return L"Yesterday, " + ClockText(t);
    if (days < 7) return std::wstring(DAYS[t.wDayOfWeek], 3) + L" " + ClockText(t);
    return std::to_wstring(t.wDay) + L" " + std::wstring(MONTHS[t.wMonth - 1], 3);
}

// ------------------------------------------------------------- backdrop ---
// What's behind the column, shrunk and blurred; the colours are left alone so the
// glass matches the panel and the Dock. Kept in memory only.
void NotifCenter::Capture(RECT r) {
    int w = r.right - r.left, h = r.bottom - r.top;
    backW = std::max(1, (w + DS - 1) / DS);
    backH = std::max(1, (h + DS - 1) / DS);
    back.assign((size_t)backW * backH, 0xFF808080);
    HDC screen = GetDC(nullptr), dc = CreateCompatibleDC(screen);
    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = backW;
    bi.bmiHeader.biHeight = -backH;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void *bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bmp && bits) {
        HGDIOBJ old = SelectObject(dc, bmp);
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
        if (StretchBlt(dc, 0, 0, backW, backH, screen, r.left, r.top, w, h, SRCCOPY)) {
            GdiFlush();
            memcpy(back.data(), bits, back.size() * 4);
        }
        SelectObject(dc, old);
    }
    if (bmp) DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);

    // three box blurs are close to a gaussian
    std::vector<DWORD> tmp(back.size());
    auto pass = [](const DWORD *src, DWORD *dst, int n, int lines, int step, int line, int R) {
        for (int l = 0; l < lines; l++) {
            const DWORD *s = src + (size_t)l * line;
            DWORD *d = dst + (size_t)l * line;
            auto at = [&](int i) { return s[(size_t)std::max(0, std::min(n - 1, i)) * step]; };
            int b = 0, g = 0, rr = 0, k = 2 * R + 1;
            for (int i = -R; i <= R; i++) { DWORD p = at(i); b += p & 255; g += (p >> 8) & 255; rr += (p >> 16) & 255; }
            for (int i = 0; i < n; i++) {
                d[(size_t)i * step] = 0xFF000000u | ((DWORD)(rr / k) << 16) | ((DWORD)(g / k) << 8) | (DWORD)(b / k);
                DWORD in = at(i + R + 1), out = at(i - R);
                b += (int)(in & 255) - (int)(out & 255);
                g += (int)((in >> 8) & 255) - (int)((out >> 8) & 255);
                rr += (int)((in >> 16) & 255) - (int)((out >> 16) & 255);
            }
        }
    };
    int R = std::max(2, (int)(3 * scale));
    for (int i = 0; i < 3; i++) {
        pass(back.data(), tmp.data(), backW, backH, 1, backW, R);
        pass(tmp.data(), back.data(), backH, backW, backW, 1, R);
    }
    // The clearer the glass, the more of the app behind shows: tone down what would
    // hide the text (the brightest parts under dark glass, the darkest under light
    // glass), all three channels alike so colours keep their hue.
    float tone = std::max(0.f, std::min(1.f, (0.60f - GlassColor().a) / 0.15f));
    if (tone > 0) for (auto &p : back) {
        float c[3] = {(float)(p & 255), (float)((p >> 8) & 255), (float)((p >> 16) & 255)};
        float l = c[0] * 0.114f + c[1] * 0.587f + c[2] * 0.299f;
        float depth = std::max(1.f, g_pal.dark ? l : 255 - l);
        float k = 1 - tone * (1 - (depth < 90 ? depth * 0.9f : 81 + (depth - 90) * 0.22f) / depth);
        DWORD o = 0xFF000000u;
        for (int i = 0; i < 3; i++) {
            float v = c[i];
            v = g_pal.dark ? v * k : 255 - (255 - v) * k;
            o |= (DWORD)v << (8 * i);
        }
        p = o;
    }
}

// -------------------------------------------------------------- drawing ---
// the sheet of glass behind everything: the blurred app behind it under the same
// tint as the panel and the Dock. A bright rim, a thin dark outline and a shadow set it off from any app.
void NotifCenter::Panel(D2D1_RECT_F r) {
    const float rad = R_PANEL();
    for (int i = 10; i >= 1; i--) {
        float e = i * 2.0f;
        Fill(D2D1::RectF(r.left - e, r.top - e + 4, r.right + e, r.bottom + e + 4), Rgb(0x000000, 0.0055f * (11 - i)), rad + e);
    }
    if (glass) rt->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), glass);
    Fill(r, GlassColor(), rad);   // the same glass as the panel and the Dock
    Stroke(D2D1::RectF(r.left - 0.5f, r.top - 0.5f, r.right + 0.5f, r.bottom + 0.5f), Rgb(0x000000, g_pal.dark ? 0.45f : 0.16f), rad + 0.5f, 1);
    Stroke(D2D1::RectF(r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f), GlassRim(), rad - 0.5f, 1);
}

// a card on the glass: a second pane, a little less clear so its text reads
void NotifCenter::Card(D2D1_RECT_F r, float rad) {
    Fill(r, g_pal.dark ? Rgb(0x3C3C44, 0.42f) : Rgb(0xFFFFFF, 0.50f), rad);
    Stroke(D2D1::RectF(r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f),
           Rgb(0xFFFFFF, g_pal.dark ? 0.10f : 0.70f), rad - 0.5f, 1);
}

// wrapped text from the top of the box, with an ellipsis when it doesn't fit
void NotifCenter::Para(const std::wstring &s, D2D1_RECT_F r, D2D1_COLOR_F c, float size) {
    IDWriteTextLayout *l = nullptr;
    if (s.empty() || FAILED(g_dw->CreateTextLayout(s.c_str(), (UINT32)s.size(), Font(size), r.right - r.left,
                                                   r.bottom - r.top, &l)))
        return;
    l->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
    l->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
    brush->SetColor(c);
    rt->DrawTextLayout(D2D1::Point2F(r.left, r.top), l, brush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    l->Release();
}

static const float NP = 12, NICON = 36, BODY = 12.5f;
static const float NTEXT = COL - NP * 2 - NICON - 10;

float NotifCenter::NoteHeight(const NoteInfo &n) {
    float body = 0;
    if (!n.body.empty()) {
        static const float line = TextHeight(L"Ag", BODY, 1000);
        body = std::min(TextHeight(n.body, BODY, NTEXT), line * 3) + 1;   // three lines at most
    }
    return std::max(NP * 2 + 18 + body, NP * 2 + NICON);
}

void NotifCenter::NoteCard(const NoteInfo &n, D2D1_RECT_F r, int g, int i, Act act) {
    Card(r, R_CARD());
    bool hot = hotGroup == g && hotNote == i;
    if (hot) Fill(r, Rgb(0xFFFFFF, g_pal.dark ? 0.05f : 0.25f), R_CARD());
    D2D1_RECT_F ic = D2D1::RectF(r.left + NP, r.top + NP, r.left + NP + NICON, r.top + NP + NICON);
    IWICBitmapSource *icon = n.aumid.empty() ? nullptr : AppIcon(n.aumid, 128, false);
    if (icon) {
        // NormalizeIcon leaves a margin around the artwork; let it use the full box
        Bitmap(NormalizeIcon(icon), D2D1::RectF(ic.left - 2, ic.top - 2, ic.right + 2, ic.bottom + 2));
    } else {
        Fill(ic, Red(), 10);
        Text(L"\xEA8F", ic, Rgb(0xFFFFFF), 18, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, true);   // bell
    }
    float tx = ic.right + 10, right = r.right - NP, ty = n.body.empty() ? (r.top + r.bottom) / 2 - 9 : r.top + NP - 1;
    std::wstring when = WhenText(n.time);
    float ww = TextWidth(when, 11) + 2;
    Text(when, D2D1::RectF(right - ww, ty, right, ty + 18), g_pal.textDim, 11, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING);
    Text(n.title, D2D1::RectF(tx, ty, right - ww - 8, ty + 18), g_pal.text, 13, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    Para(n.body, D2D1::RectF(tx, ty + 18, right, r.bottom - NP + 2), g_pal.text, BODY);
    if (hot) {   // the round x on the corner, first in the hit list so it wins
        float cx = r.left + 5, cy = r.top + 5;
        Circle(cx, cy, 10.8f, Rgb(0x000000, 0.18f));
        Circle(cx, cy, 10, g_pal.dark ? Rgb(0x55555A) : Rgb(0xF4F4F6));
        D2D1_COLOR_F c = g_pal.dark ? Rgb(0xF5F5F7) : Rgb(0x4A4A4E);
        Line(cx - 3.2f, cy - 3.2f, cx + 3.2f, cy + 3.2f, c, 1.5f);
        Line(cx + 3.2f, cy - 3.2f, cx - 3.2f, cy + 3.2f, c, 1.5f);
        hits.push_back({D2D1::RectF(cx - 12, cy - 12, cx + 12, cy + 12), A_CLEAR, g, i});
    }
    hits.push_back({r, act, g, i});
}

void NotifCenter::Pill(D2D1_RECT_F r, const std::wstring &text, Act act, int g, bool icon) {
    Card(r, (r.bottom - r.top) / 2);
    Text(text, r, g_pal.text, icon ? 10.f : 12.f, DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER, icon);
    hits.push_back({r, act, g, -1});
}

float NotifCenter::DrawNotes(float x, float y) {
    float r = x + COL;
    if (!loaded) return y;
    // the header: Show less (when the stack is open), Notification Settings, Clear all
    Text(L"Notification Center", D2D1::RectF(x + 4, y, r - 150, y + 26), g_pal.text, 15, DWRITE_FONT_WEIGHT_BOLD);
    float bx = r;
    if (!groups.empty()) { Pill(D2D1::RectF(bx - 26, y, bx, y + 26), L"\xE711", A_CLEARALL, -1, true); bx -= 26 + 8; }
    Pill(D2D1::RectF(bx - 26, y, bx, y + 26), L"\xE713", A_SETTINGS, -1, true);
    bx -= 26 + 8;
    if (allOpen && groups.size() > 1) Pill(D2D1::RectF(bx - 84, y, bx, y + 26), L"Show less", A_COLLAPSEALL, -1);
    y += 26 + 10;
    // the edges of the cards beneath a stack's top card
    auto edges = [&](float top, float h, int under) {
        for (int k = under; k >= 1; k--) {
            // only the strip below the card above it: it would show through the glass
            float in = 10.f * k, off = 7.f * k;
            rt->PushAxisAlignedClip(D2D1::RectF(x - SPILL, top + h + off - 7, r + SPILL, top + h + 40), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            Card(D2D1::RectF(x + in, top + off + h - 40, r - in, top + off + h), R_CARD());
            rt->PopAxisAlignedClip();
        }
    };
    if (groups.empty()) {
        if (access != NoteList::Allowed) {   // Windows is set to not let apps read them
            D2D1_RECT_F c = D2D1::RectF(x, y, r, y + 60);
            Card(c, R_CARD());
            Text(L"Show your notifications here", D2D1::RectF(x + 16, y + 11, r - 16, y + 30), g_pal.text, 13, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            Text(L"Allow notification access in Windows Settings", D2D1::RectF(x + 16, y + 29, r - 16, y + 48), g_pal.textDim, 12);
            hits.push_back({c, A_ACCESS, -1, -1});
            return y + 60 + CGAP;
        }
        Text(L"No Notifications", D2D1::RectF(x, y, r, y + 34), g_pal.textDim, 13,
             DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
        return y + 34 + CGAP;
    }
    if (groups.size() > 1 && !allOpen) {   // several apps: the newest on top of one stack
        size_t total = 0;
        for (auto &gr : groups) total += gr.notes.size();
        float h = NoteHeight(groups[0].notes[0]);
        int under = (int)std::min<size_t>(total - 1, 2);
        edges(y, h, under);
        NoteCard(groups[0].notes[0], D2D1::RectF(x, y, r, y + h), -2, -1, A_EXPANDALL);   // its x clears them all
        return y + h + under * 7 + CGAP;
    }
    for (int g = 0; g < (int)groups.size(); g++) {
        auto &n = groups[g].notes;
        if (n.size() > 1 && expanded.count(groups[g].key)) {
            Text(n[0].app, D2D1::RectF(x + 4, y, r - 128, y + 26), g_pal.text, 13.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
            Pill(D2D1::RectF(r - 26 - 8 - 84, y, r - 26 - 8, y + 26), L"Show less", A_COLLAPSE, g);
            Pill(D2D1::RectF(r - 26, y, r, y + 26), L"\xE711", A_CLEAR, g, true);
            y += 26 + 8;
            for (int i = 0; i < (int)n.size(); i++) {
                float h = NoteHeight(n[i]);
                if (y < H() && y + h > 0) NoteCard(n[i], D2D1::RectF(x, y, r, y + h), g, i, A_OPEN);
                y += h + 8;
            }
            y += CGAP - 8;
            continue;
        }
        float h = NoteHeight(n[0]);
        int under = std::min((int)n.size() - 1, 2);
        edges(y, h, under);
        // a stack opens out when clicked; a single one opens its app. note -1 = the whole stack
        bool stack = n.size() > 1;
        NoteCard(n[0], D2D1::RectF(x, y, r, y + h), g, stack ? -1 : 0, stack ? A_EXPAND : A_OPEN);
        y += h + under * 7 + CGAP;
    }
    return y;
}

void NotifCenter::DrawDate(D2D1_RECT_F r, const SYSTEMTIME &now) {
    Card(r, R_CARD());
    float x = r.left + 16;
    std::wstring day = DAYS[now.wDayOfWeek];
    CharUpperW(&day[0]);
    Text(day, D2D1::RectF(x, r.top + 14, r.right - 8, r.top + 30), Red(), 11.5f, DWRITE_FONT_WEIGHT_BOLD);
    Text(std::to_wstring(now.wDay), D2D1::RectF(x - 2, r.top + 30, r.right - 8, r.top + 82), g_pal.text, 44);
    Text(std::wstring(MONTHS[now.wMonth - 1]) + L" " + std::to_wstring(now.wYear),
         D2D1::RectF(x, r.bottom - 50, r.right - 8, r.bottom - 32), g_pal.text, 13, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    Text(L"Week " + std::to_wstring(WeekNumber(now)), D2D1::RectF(x, r.bottom - 32, r.right - 8, r.bottom - 14), g_pal.textDim, 12);
}

void NotifCenter::Hand(float cx, float cy, float deg, float from, float to, float w, D2D1_COLOR_F c) {
    if (!roundCap)
        g_d2d->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND), nullptr, 0, &roundCap);
    float a = deg * 3.14159265f / 180, sx = sinf(a), sy = -cosf(a);
    brush->SetColor(c);
    rt->DrawLine(D2D1::Point2F(cx + sx * from, cy + sy * from), D2D1::Point2F(cx + sx * to, cy + sy * to), brush, w, roundCap);
}

void NotifCenter::DrawClock(D2D1_RECT_F r, const SYSTEMTIME &now) {
    Card(r, R_CARD());
    float cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2, R = (r.right - r.left) / 2 - 13;
    D2D1_COLOR_F ink = g_pal.dark ? Rgb(0xF5F5F7) : Rgb(0x111113);
    Circle(cx, cy, R, g_pal.dark ? Rgb(0x0C0C0E, 0.85f) : Rgb(0xFFFFFF));
    for (int i = 0; i < 60; i++) {
        bool hour = i % 5 == 0;
        Hand(cx, cy, i * 6.f, R - (hour ? 6.f : 5.f), R - 3, hour ? 1.6f : 0.8f, WithAlpha(ink, hour ? 0.8f : 0.35f));
    }
    for (int i = 1; i <= 12; i++) {
        float a = i * 30 * 3.14159265f / 180, tx = cx + sinf(a) * (R - 16), ty = cy - cosf(a) * (R - 16);
        Text(std::to_wstring(i), D2D1::RectF(tx - 12, ty - 9, tx + 12, ty + 9), ink, 12, DWRITE_FONT_WEIGHT_SEMI_BOLD,
             DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    float m = now.wMinute + now.wSecond / 60.f, h = now.wHour % 12 + m / 60;
    auto hand = [&](float deg, float len) {   // a thin stem, then the thick part
        Hand(cx, cy, deg, 0, 10, 1.8f, ink);
        Hand(cx, cy, deg, 10, len, 4.4f, ink);
    };
    hand(h * 30, R * 0.56f);
    hand(m * 6, R * 0.86f);
    Circle(cx, cy, 3.4f, ink);
    Hand(cx, cy, now.wSecond * 6.f, -11, R - 5, 1.2f, Rgb(ORANGE));
    Circle(cx, cy, 2.2f, Rgb(ORANGE));
}

float NotifCenter::DrawMonth(float x, float y, const SYSTEMTIME &now) {
    SYSTEMTIME first = {};
    first.wYear = (WORD)year; first.wMonth = (WORD)(month + 1); first.wDay = 1;
    FILETIME ft;
    SystemTimeToFileTime(&first, &ft);
    FileTimeToSystemTime(&ft, &first);   // fills in the weekday
    int start = FirstWeekday(), lead = (first.wDayOfWeek - start + 7) % 7, days = DaysInMonth(month, year);
    int rows = (lead + days + 6) / 7;
    const float cellH = 28, top = 66;
    float h = top + rows * cellH + 10;
    D2D1_RECT_F r = D2D1::RectF(x, y, x + COL, y + h);
    Card(r, R_CARD());
    bool cur = month == now.wMonth - 1 && year == now.wYear;
    std::wstring t = MONTHS[month];
    if (year != now.wYear) t += L" " + std::to_wstring(year);
    D2D1_RECT_F tr = D2D1::RectF(x + 18, y + 12, x + 24 + TextWidth(t, 15, DWRITE_FONT_WEIGHT_BOLD), y + 36);
    Text(t, tr, Red(), 15, DWRITE_FONT_WEIGHT_BOLD);
    if (!cur) hits.push_back({tr, A_TODAY, -1, -1});   // back to this month
    D2D1_RECT_F prev = D2D1::RectF(r.right - 70, y + 10, r.right - 42, y + 38);
    D2D1_RECT_F next = D2D1::RectF(r.right - 40, y + 10, r.right - 12, y + 38);
    Text(L"\xE76B", prev, g_pal.textDim, 11, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, true);
    Text(L"\xE76C", next, g_pal.textDim, 11, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, true);
    hits.push_back({prev, A_PREV, -1, -1});
    hits.push_back({next, A_NEXT, -1, -1});
    float gx = x + 12, cw = (COL - 24) / 7;
    for (int i = 0; i < 7; i++) {
        int wd = (start + i) % 7;
        Text(std::wstring(DAYS[wd], 1), D2D1::RectF(gx + i * cw, y + 44, gx + (i + 1) * cw, y + 62),
             wd == 0 || wd == 6 ? g_pal.textFaint : g_pal.textDim, 11, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    for (int d = 1; d <= days; d++) {
        int idx = lead + d - 1, col = idx % 7, wd = (start + col) % 7;
        float cx = gx + col * cw + cw / 2, cy = y + top + (idx / 7) * cellH + cellH / 2;
        bool today = cur && d == now.wDay;
        if (today) Circle(cx, cy, 12.5f, Red());
        Text(std::to_wstring(d), D2D1::RectF(cx - cw / 2, cy - cellH / 2, cx + cw / 2, cy + cellH / 2),
             today ? Rgb(0xFFFFFF) : wd == 0 || wd == 6 ? g_pal.textDim : g_pal.text, 13,
             today ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_MEDIUM, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    return y + h;
}

void NotifCenter::OnPaint() {
    ID2D1Bitmap *bmp = nullptr;
    if (!back.empty() &&
        SUCCEEDED(rt->CreateBitmap(D2D1::SizeU(backW, backH), back.data(), backW * 4,
                                   D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED)),
                                   &bmp)) && bmp) {
        rt->CreateBitmapBrush(bmp, D2D1::BitmapBrushProperties(D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP,
                                                              D2D1_BITMAP_INTERPOLATION_MODE_LINEAR),
                              D2D1::BrushProperties(1.f, D2D1::Matrix3x2F::Scale(DS / scale, DS / scale)), &glass);
        bmp->Release();
    }
    SYSTEMTIME now;
    GetLocalTime(&now);
    // the glass drops down; the picture inside it stays still, so it reads as glass.
    // Another pass when the cards' height changed (the glass follows it) or they got
    // shorter than the scroll position.
    float x = SPILL;
    for (int pass = 0; pass < 3; pass++) {
        rt->Clear(D2D1::ColorF(0, 0, 0, 0));
        hits.clear();
        float oldH = PanelH();
        D2D1_RECT_F pr = PanelRect();
        Panel(pr);
        rt->PushAxisAlignedClip(D2D1::RectF(pr.left, pr.top + 2, pr.right, pr.bottom - 2), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        float y0 = pr.top + PAD - scroll, y = DrawNotes(x, y0);
        float half = (COL - CGAP) / 2;
        DrawDate(D2D1::RectF(x, y, x + half, y + half), now);
        DrawClock(D2D1::RectF(x + half + CGAP, y, x + COL, y + half), now);
        y += half + CGAP;
        y = DrawMonth(x, y, now);
        rt->PopAxisAlignedClip();
        contentH = y - y0;
        if (scroll > MaxScroll()) { scroll = MaxScroll(); continue; }
        if (fabsf(PanelH() - oldH) < 0.5f) break;
    }
    SafeRelease(glass);
}

// ------------------------------------------------------------ behaviour ---
void NotifCenter::SetNotes(std::vector<NoteInfo> items) {
    // forget removals Windows' list has caught up with
    std::set<UINT32> still;
    for (auto &n : items) if (removed.count(n.id)) still.insert(n.id);
    removed = still;
    groups.clear();
    for (auto &n : items) {
        if (removed.count(n.id)) continue;
        std::wstring key = n.aumid.empty() ? n.app : n.aumid;
        size_t i = 0;
        while (i < groups.size() && groups[i].key != key) i++;
        if (i == groups.size()) groups.push_back({key, {}});
        groups[i].notes.push_back(n);
    }
}

// g -1: everything, n -1: the whole app stack
void NotifCenter::Remove(int g, int n) {
    std::vector<UINT32> ids;
    std::vector<NoteInfo> left;
    for (int i = 0; i < (int)groups.size(); i++)
        for (int k = 0; k < (int)groups[i].notes.size(); k++) {
            const NoteInfo &no = groups[i].notes[k];
            if ((g < 0 || i == g) && (n < 0 || k == n)) ids.push_back(no.id);
            else left.push_back(no);
        }
    std::set<UINT32> gone = removed;
    gone.insert(ids.begin(), ids.end());
    SetNotes(left);
    removed = gone;   // Windows hasn't confirmed these yet
    hotGroup = hotNote = -1;
    if (!demo) NotesRemove(ids);
}

void NotifCenter::StartSlide() {
    waiting = false;
    BOOL anim = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &anim, 0);
    t0 = GetTickCount64() - (anim ? 0 : 1000);   // Windows' animations are off: jump there
    SetTimer(hwnd, T_ANIM, 10, nullptr);
}

void NotifCenter::Open(RECT r) {
    scale = DpiScaleForMonitor(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST));
    Capture(r);
    SYSTEMTIME st;
    GetLocalTime(&st);
    month = st.wMonth - 1;
    year = st.wYear;
    scroll = 0;
    hotGroup = hotNote = -1;
    expanded.clear();
    allOpen = false;
    slide = 1;
    ticks = 0;
    opening = true;
    closing = false;
    if (!hwnd) Create(Surface::Layered, L"GoldenGateNotifications", WS_EX_TOPMOST, r, nullptr, false);
    else Move(r);
    Show(true, true);
    ForceForeground(hwnd);
    SetTimer(hwnd, T_TICK, 1000, nullptr);
    // give the list a moment, so the widgets don't jump down right after opening
    waiting = !demo;
    t0 = GetTickCount64();
    if (waiting) { Fetch(); SetTimer(hwnd, T_ANIM, 10, nullptr); }
    else StartSlide();
}

void NotifCenter::Close() {
    if (!Visible() || closing) return;
    opening = false;
    closing = true;
    StartSlide();
}

LRESULT NotifCenter::OnMessage(UINT msg, WPARAM wp, LPARAM lp, bool &handled) {
    if (msg == WM_GG_NOTES) {
        handled = true;
        std::unique_ptr<NoteList> l((NoteList *)lp);
        fetching = false;
        loaded = true;
        access = l->access;
        if (l->ok || access != NoteList::Allowed) SetNotes(std::move(l->items));   // keep the old list if reading failed
        if (waiting) StartSlide();
        else if (Visible() && !closing) Invalidate();
        return 0;
    }
    if (msg == WM_TIMER && wp == T_TICK) {
        handled = true;
        if (++ticks % 2 == 0) Fetch();
        if (!opening && !closing) Invalidate();   // second hand, "5m ago"
        return 0;
    }
    if (msg == WM_TIMER && wp == T_ANIM) {
        handled = true;
        ULONGLONG now = GetTickCount64();
        if (waiting) {
            if (now - t0 > 180) StartSlide();
            return 0;
        }
        float p = std::min(1.f, (now - t0) / (closing ? 170.f : 260.f));
        slide = closing ? p * p : powf(1 - p, 3);
        if (p >= 1) {
            KillTimer(hwnd, T_ANIM);
            if (closing) {
                KillTimer(hwnd, T_TICK);
                closing = false;
                Show(false);
                back.clear();
                return 0;
            }
            opening = false;
        }
        Invalidate();
        return 0;
    }
    handled = false;
    return 0;
}

void NotifCenter::OnMouse(UINT msg, float x, float y, WPARAM wp) {
    if (opening || closing) return;
    if (msg == WM_MOUSEWHEEL) {
        float s = std::max(0.f, std::min(MaxScroll(), scroll - GET_WHEEL_DELTA_WPARAM(wp) / 120.f * 70));
        if (s != scroll) { scroll = s; hotGroup = hotNote = -1; Invalidate(); }
        return;
    }
    D2D1_RECT_F pr = PanelRect();
    bool onPanel = x >= pr.left && x <= pr.right && y >= pr.top && y <= pr.bottom;
    const Hit *h = nullptr;
    if (onPanel) for (auto &k : hits)   // cards scrolled out of the panel don't count
        if (x >= k.r.left && x <= k.r.right && y >= k.r.top && y <= k.r.bottom) { h = &k; break; }
    if (msg == WM_MOUSEMOVE) {
        bool card = h && (h->act == A_OPEN || h->act == A_EXPAND || h->act == A_EXPANDALL || (h->act == A_CLEAR && h->group == hotGroup && h->note == hotNote));
        int g = card ? h->group : -1, n = card ? h->note : -1;
        if (g != hotGroup || n != hotNote) { hotGroup = g; hotNote = n; Invalidate(); }
        return;
    }
    if (msg != WM_LBUTTONUP) return;
    if (!h) {   // on the glass or a widget: nothing; beside it (its shadow): close
        if (!onPanel) Close();
        return;
    }
    Hit k = *h;   // painting rebuilds the list
    switch (k.act) {
    case A_EXPAND: expanded.insert(groups[k.group].key); hotGroup = hotNote = -1; break;
    case A_EXPANDALL: allOpen = true; hotGroup = hotNote = -1; break;
    case A_COLLAPSEALL: allOpen = false; expanded.clear(); scroll = 0; break;
    case A_COLLAPSE: expanded.erase(groups[k.group].key); break;
    case A_CLEAR: Remove(k.group, k.note); break;
    case A_CLEARALL: Remove(-1, -1); break;
    case A_PREV: if (--month < 0) { month = 11; year--; } break;
    case A_NEXT: if (++month > 11) { month = 0; year++; } break;
    case A_TODAY: { SYSTEMTIME s; GetLocalTime(&s); month = s.wMonth - 1; year = s.wYear; break; }
    case A_SETTINGS: Close(); ShellOpen(L"ms-settings:notifications"); return;
    case A_ACCESS: Close(); ShellOpen(L"ms-settings:privacy-notifications"); return;
    case A_OPEN: {   // go to the app, like macOS, and take the notification off the list
        NoteInfo n = groups[k.group].notes[k.note];
        Remove(k.group, k.note);
        Close();
        if (n.aumid.empty() || demo) return;
        std::wstring want = Lower(n.aumid);
        for (auto &w : ListAppWindows()) if (Lower(w.aumid) == want) { ActivateWindow(w.hwnd); return; }
        LaunchApp(n.aumid);
        return;
    }
    }
    Invalidate();
}

// in the middle of the monitor, from under the panel down to the bottom: with the
// Windows taskbar hidden that's the very bottom (the Dock's reserved strip is in the
// middle). The glass itself is only as tall as its cards.
static RECT ColumnRect(HMONITOR mon, int top) {
    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfo(mon, &mi);
    float sc = DpiScaleForMonitor(mon);
    int w = (int)((SPILL * 2 + COL) * sc + 0.5f), cx = (mi.rcMonitor.left + mi.rcMonitor.right) / 2;
    return {cx - w / 2, top, cx - w / 2 + w, g_set.taskbar == 2 ? mi.rcMonitor.bottom : mi.rcWork.bottom};
}

void CalendarToggle(RECT anchor) {
    if (!g_nc) g_nc = new NotifCenter();
    if (g_nc->Visible() && !g_nc->closing) { g_nc->Close(); return; }
    if (g_nc->Visible()) g_nc->Show(false);   // reopened while sliding out: don't photograph ourselves
    g_nc->Open(ColumnRect(MonitorFromRect(&anchor, MONITOR_DEFAULTTONEAREST), anchor.bottom));
}

void CalendarHide() { if (g_nc) g_nc->Close(); }

// diagnostic (--test-center): the column with sample notifications, beside a running copy
void CalendarDemo(bool expanded) {
    if (!g_nc) g_nc = new NotifCenter();
    FILETIME f;
    GetSystemTimeAsFileTime(&f);
    ULONGLONG now = Ticks(f), m = 600000000ULL;
    g_nc->demo = g_nc->loaded = true;
    g_nc->SetNotes({
        {1, L"Microsoft.WindowsCalculator_8wekyb3d8bbwe!App", L"Calculator", L"Sample title", L"A short message.", now},
        {2, L"Chrome", L"Google Chrome", L"Build finished",
         L"All 128 checks passed. This longer sample wraps onto more lines to show how the text is cut off with an "
         L"ellipsis after three full lines, so nothing spills out of the card at all.", now - 5 * m},
        {3, L"Chrome", L"Google Chrome", L"Second in the stack", L"Earlier message", now - 130 * m},
        {4, L"Chrome", L"Google Chrome", L"Third in the stack", L"Oldest message", now - 1500 * m},
        {5, L"", L"Unknown app", L"No icon and no body text", L"", now - 4000 * m},
    });
    MONITORINFO mi = {sizeof(mi)};
    HMONITOR mon = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    GetMonitorInfo(mon, &mi);
    g_nc->Open(ColumnRect(mon, mi.rcMonitor.top + (int)(PanelBottom() * DpiScaleForMonitor(mon))));
    if (expanded) { g_nc->allOpen = true; g_nc->expanded.insert(L"Chrome"); }
}
