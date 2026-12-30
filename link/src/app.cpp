// The Conviction Link window.
#include "session.h"
#include <dwmapi.h>
#include <objidl.h>
#include <shellapi.h>
#include <commctrl.h>

#include <algorithm>
#include <functional>
namespace Gdiplus {
using std::max;
using std::min;
}
#include <gdiplus.h>

namespace gp = Gdiplus;

const gp::Color kBack(255, 14, 15, 17), kPanel(255, 28, 30, 33), kLine(255, 62, 65, 70), kText(255, 240, 240, 238),
    kSoft(255, 168, 171, 176), kRed(255, 196, 22, 32), kRedHot(255, 224, 40, 50), kGreen(255, 96, 208, 120);

enum { HOST = 101, JOIN, CONNECT, BACK, COPY, PLAY, AGAIN, DETAILS, CODE };
enum Screen { HOME, TYPE, LIVE, STUCK, STOPPING };

Options g_opt;
HWND g_wnd, g_code;
Screen g_screen = HOME;
View g_view;
std::unique_ptr<Session> g_session;
std::string g_note, g_error;  // g_note: from start-up; g_error: under the code box
bool g_closing = false, g_game = false, g_canRun = true, g_ignoreGame = false;
ULONGLONG g_copied = 0;
float g_scale = 1;
HFONT g_editFont;
HBRUSH g_editBack;
int g_hot = 0;

int S(float v) { return (int)(v * g_scale + 0.5f); }
std::wstring Wide(const std::string& s) { return std::wstring(s.begin(), s.end()); }

// --------------------------------------------------------------------------------------------- clipboard
std::string g_clipFile;  // tests leave the clipboard alone

bool Copy(const std::string& s) {
    if (!g_clipFile.empty()) {
        FILE* f = fopen(g_clipFile.c_str(), "w");
        if (f) fputs(s.c_str(), f), fclose(f);
        return true;
    }
    for (int i = 0; i < 20; ++i) {
        if (!OpenClipboard(g_wnd)) {
            Sleep(25);
            continue;
        }
        EmptyClipboard();
        HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, s.size() + 1);
        if (h) {
            memcpy(GlobalLock(h), s.c_str(), s.size() + 1);
            GlobalUnlock(h);
            if (!SetClipboardData(CF_TEXT, h)) GlobalFree(h);
        }
        CloseClipboard();
        return h != nullptr;
    }
    return false;
}

std::string CodeOnClipboard() {
    std::string s;
    if (!g_clipFile.empty() || !IsClipboardFormatAvailable(CF_TEXT) || !OpenClipboard(g_wnd)) return s;
    if (HANDLE h = GetClipboardData(CF_TEXT))
        if (const char* p = (const char*)GlobalLock(h)) {
            s.assign(p, strnlen(p, 40));
            GlobalUnlock(h);
        }
    CloseClipboard();
    return TidyCode(s);
}

// --------------------------------------------------------------------------------------------- layout
struct Button {
    int id;
    const wchar_t* text;
    float x, y, w, h;
    bool main;
};

std::vector<Button> Buttons() {
    switch (g_screen) {
        case HOME: return {{HOST, L"HOST", 40, 196, 210, 84, true}, {JOIN, L"JOIN", 270, 196, 210, 84, false}};
        case TYPE: return {{CONNECT, L"CONNECT", 40, 264, 210, 52, true}, {BACK, L"BACK", 270, 264, 210, 52, false}};
        case STUCK: return {{AGAIN, L"TRY AGAIN", 40, 296, 210, 52, true},
                            {DETAILS, GetTickCount64() - g_copied < 2500 ? L"COPIED" : L"COPY DETAILS", 270, 296, 210, 52, false}};
        case STOPPING: return {};
        case LIVE: break;
    }
    if (g_view.phase == SHARING)
        return {{COPY, GetTickCount64() - g_copied < 2500 ? L"COPIED" : L"COPY CODE", 40, 296, 210, 52, true},
                {BACK, L"CANCEL", 270, 296, 210, 52, false}};
    if (g_view.phase == CONNECTED) {
        if (g_game) return {{BACK, L"DISCONNECT", 40, 296, 210, 52, false}};
        return {{PLAY, L"START CONVICTION", 40, 296, 210, 52, true}, {BACK, L"DISCONNECT", 270, 296, 210, 52, false}};
    }
    return {{BACK, L"CANCEL", 40, 296, 210, 52, false}};
}

void Layout() {
    auto want = Buttons();
    for (int id = HOST; id <= DETAILS; ++id) {
        HWND b = GetDlgItem(g_wnd, id);
        auto it = std::find_if(want.begin(), want.end(), [&](const Button& x) { return x.id == id; });
        if (it == want.end()) {
            if (IsWindowVisible(b)) ShowWindow(b, SW_HIDE);
            continue;
        }
        wchar_t old[40];
        GetWindowTextW(b, old, 40);
        if (wcscmp(old, it->text)) {
            SetWindowTextW(b, it->text);
            InvalidateRect(b, nullptr, FALSE);
        }
        bool on = g_canRun && (g_screen != HOME || !g_game || g_ignoreGame);
        if (!!IsWindowEnabled(b) != on) EnableWindow(b, on);
        SetWindowPos(b, nullptr, S(it->x), S(it->y), S(it->w), S(it->h), SWP_NOZORDER | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
    SetWindowPos(g_code, nullptr, S(54), S(197), S(410), S(40), SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(g_code, g_screen == TYPE ? SW_SHOWNA : SW_HIDE);
}

void Show(Screen s) {
    g_screen = s;
    g_hot = 0;
    Layout();
    InvalidateRect(g_wnd, nullptr, FALSE);
    if (s == TYPE) SetFocus(g_code);
    else if (!Buttons().empty()) SetFocus(GetDlgItem(g_wnd, Buttons()[0].id));
}

// --------------------------------------------------------------------------------------------- drawing
struct Pen {
    gp::Graphics& g;
    void Text(const std::wstring& t, float x, float y, float w, float h, float size, gp::Color c, int style = 0,
              gp::StringAlignment a = gp::StringAlignmentNear, bool wrap = true) {
        gp::FontFamily bahn(L"Bahnschrift"), ui(L"Segoe UI");
        gp::Font f(bahn.IsAvailable() ? &bahn : &ui, size * g_scale, style, gp::UnitPixel);
        gp::StringFormat sf(gp::StringFormat::GenericTypographic());
        sf.SetAlignment(a);
        if (a == gp::StringAlignmentCenter) sf.SetLineAlignment(a);
        if (!wrap) sf.SetFormatFlags(gp::StringFormatFlagsNoWrap);
        gp::SolidBrush b(c);
        g.DrawString(t.c_str(), -1, &f, gp::RectF(x * g_scale, y * g_scale, w * g_scale, h * g_scale), &sf, &b);
    }
    float Width(const wchar_t* t, float size) {
        gp::FontFamily bahn(L"Bahnschrift"), ui(L"Segoe UI");
        gp::Font f(bahn.IsAvailable() ? &bahn : &ui, size * g_scale, gp::FontStyleBold, gp::UnitPixel);
        gp::StringFormat sf(gp::StringFormat::GenericTypographic());
        sf.SetFormatFlags(sf.GetFormatFlags() | gp::StringFormatFlagsMeasureTrailingSpaces);
        gp::RectF r;
        g.MeasureString(t, -1, &f, gp::PointF(0, 0), &sf, &r);
        return r.Width / g_scale;
    }
    void Box(float x, float y, float w, float h, gp::Color c) {
        gp::SolidBrush b(c);
        g.FillRectangle(&b, x * g_scale, y * g_scale, w * g_scale, h * g_scale);
    }
};

std::wstring Clock(int s) {
    wchar_t t[16];
    swprintf(t, 16, L"%d:%02d", s / 60, s % 60);
    return t;
}

void Draw(gp::Graphics& g) {
    g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    g.SetTextRenderingHint(gp::TextRenderingHintAntiAlias);
    g.Clear(kBack);
    Pen p{g};
    const float W = 440;
    p.Text(L"CONVICTION", 40, 30, W, 40, 30, kText, gp::FontStyleBold);
    p.Text(L"LINK", 40 + p.Width(L"CONVICTION ", 30), 30, 120, 40, 30, kRedHot, gp::FontStyleBold);
    p.Box(40, 70, 440, 2, kRed);

    auto head = [&](const wchar_t* t) { p.Text(t, 40, 96, W, 30, 21, kText, gp::FontStyleBold); };
    auto body = [&](const std::wstring& t, float y, gp::Color c = kSoft, float h = 70) { p.Text(t, 40, y, W, h, 15.5f, c); };

    if (g_screen == HOME) {
        head(L"PLAY CO-OP WITH A FRIEND");
        if (!g_canRun) body(Wide(g_note), 128, kText);
        else if (g_game && !g_ignoreGame) body(L"Conviction is already running. Close it first: Conviction Link has to be connected before the game starts.", 128, kText);
        else body(L"One of you hosts and gets a code. The other joins with it. You both need the test pack installed, and do this before starting the game.", 128);
        body(L"You'll be connected to each other's PCs, so play with someone you trust. Conviction Link's server swaps your "
             L"internet addresses, then forgets them.", 304);
        if (g_canRun && !g_note.empty()) p.Text(Wide(g_note), 40, 366, W, 20, 11, kSoft);
        return;
    }
    if (g_screen == TYPE) {
        head(L"ENTER YOUR PARTNER'S CODE");
        body(L"It looks like TIGER-4821.", 128);
        p.Box(40, 188, 440, 56, g_error.empty() ? kLine : kRedHot);
        p.Box(41.5f, 189.5f, 437, 53, kPanel);
        if (!g_error.empty()) body(Wide(g_error), 332, kText);
        return;
    }
    if (g_screen == STOPPING) {
        head(L"STOPPING");
        body(L"Just a moment.", 128);
        return;
    }
    if (g_screen == STUCK) {
        head(g_view.lost ? L"DISCONNECTED" : L"THAT DIDN'T WORK");
        body(Wide(g_view.problem), 128, kText, 90);
        body(L"Testing with us? Copy details makes a short report to paste into Discord. No addresses in it.", 246);
        if (g_view.lost) body(L"If Conviction is still open, leave the match. You can connect again with a new code without closing the game.", 190);
        return;
    }
    switch (g_view.phase) {
        case GETTING:
            head(g_session->Host() ? L"GETTING YOUR CODE" : L"FINDING YOUR PARTNER");
            body(L"This takes a few seconds.", 128);
            break;
        case SHARING:
            head(L"SEND THIS CODE TO YOUR PARTNER");
            body(L"In a private message, or just say it out loud. It works once.", 128);
            p.Box(40, 164, 440, 84, kPanel);
            p.Box(40, 164, 5, 84, kRed);
            p.Text(Wide(g_view.code), 40, 166, 440, 84, 46, kText, gp::FontStyleBold, gp::StringAlignmentCenter, false);
            body(L"Waiting for them to join   " + Clock(g_view.seconds), 260);
            break;
        case CONNECTING:
            head(L"CONNECTING");
            if (g_view.seconds < 15) body(L"Finding a way between your two PCs   " + Clock(g_view.seconds), 128);
            else body(L"Still trying   " + Clock(g_view.seconds) + L"\nIf Windows Firewall is asking about Conviction Link, allow it.", 128);
            break;
        case CONNECTED: {
            gp::SolidBrush dot(kGreen);
            g.FillEllipse(&dot, 40 * g_scale, 102 * g_scale, 13 * g_scale, 13 * g_scale);
            p.Text(L"CONNECTED", 62, 96, 200, 30, 21, kText, gp::FontStyleBold);
            std::wstring q = g_view.ping < 0 ? L"" : L"Ping " + std::to_wstring(g_view.ping) + L" ms, " + (g_view.relayed ? L"through the relay" : L"direct");
            p.Text(q, 240, 101, 240, 24, 15.5f, kSoft, 0, gp::StringAlignmentFar, false);
            body(L"In the game, open Coop & Multiplayer, then LAN.", 140, kText);
            p.Box(40, 172, 440, 64, kPanel);
            p.Box(40, 172, 5, 64, kRed);
            p.Text(g_session->Host() ? L"Pick Create. Your partner will find your lobby and join."
                                     : L"Wait for your partner to pick Create, then press Refresh and join.", 62, 183, 404, 46, 15.5f, kText);
            body(g_game ? L"Keep this window open while you play." : L"Keep this window open while you play. The button starts the Steam version; you can also start the game yourself.", 246);
            break;
        }
        case ENDED: break;
    }
}

void DrawButton(const DRAWITEMSTRUCT& d) {
    int w = d.rcItem.right, h = d.rcItem.bottom;
    gp::Bitmap bmp(w, h);
    gp::Graphics g(&bmp);
    g.SetTextRenderingHint(gp::TextRenderingHintAntiAlias);
    bool main = false, off = d.itemState & ODS_DISABLED, down = d.itemState & ODS_SELECTED, hot = g_hot == (int)d.CtlID;
    for (auto& b : Buttons())
        if (b.id == (int)d.CtlID) main = b.main;
    gp::Color fill = off ? kPanel : main ? (hot && !down ? kRedHot : kRed) : hot ? gp::Color(255, 44, 47, 51) : kPanel;
    g.Clear(fill);
    if (d.itemState & ODS_FOCUS && !off) {
        gp::Pen line(kText, 2 * g_scale);
        g.DrawRectangle(&line, g_scale * 3, g_scale * 3, w - g_scale * 6, h - g_scale * 6);
    } else if (!main || off) {
        gp::Pen line(kLine, g_scale);
        g.DrawRectangle(&line, 0.f, 0.f, w - 1.f, h - 1.f);
    }
    wchar_t t[40];
    GetWindowTextW(d.hwndItem, t, 40);
    // Centred by the height of a capital letter, so buttons side by side line up.
    gp::FontFamily bahn(L"Bahnschrift"), ui(L"Segoe UI");
    gp::StringFormat sf(gp::StringFormat::GenericTypographic());
    auto outline = [&](gp::GraphicsPath& path, const wchar_t* str) {
        path.AddString(str, -1, bahn.IsAvailable() ? &bahn : &ui, gp::FontStyleBold, (h > S(60) ? 26 : 17) * g_scale, gp::PointF(0, 0), &sf);
        gp::RectF r;
        path.GetBounds(&r);
        return r;
    };
    gp::GraphicsPath cap(gp::FillModeWinding), path(gp::FillModeWinding);
    gp::RectF high = outline(cap, L"H"), wide = outline(path, t);
    g.SetSmoothingMode(gp::SmoothingModeAntiAlias);
    g.TranslateTransform((w - wide.Width) / 2 - wide.X, (h - high.Height) / 2 - high.Y);
    gp::SolidBrush ink(off ? gp::Color(255, 104, 107, 112) : kText);
    g.FillPath(&ink, &path);
    gp::Graphics(d.hDC).DrawImage(&bmp, 0, 0, w, h);
}

// --------------------------------------------------------------------------------------------- behaviour
void Begin(bool host, const std::string& code) {
    g_view = View{};
    g_session = std::make_unique<Session>(host, code, g_opt);
    Show(LIVE);
}

void Leave() {
    if (!g_session) return Show(HOME);
    g_session->Cancel();  // Tick goes on once it has stopped
    Show(STOPPING);
    SetTimer(g_wnd, 1, 50, nullptr);
}

void Press(int id) {
    switch (id) {
        case HOST: Begin(true, ""); break;
        case JOIN: {
            g_error.clear();
            std::string c = CodeOnClipboard();
            SetWindowTextA(g_code, c.c_str());
            Show(TYPE);
            SendMessage(g_code, EM_SETSEL, 0, -1);
            break;
        }
        case CONNECT: {
            char t[64];
            GetWindowTextA(g_code, t, 64);
            std::string c = TidyCode(t);
            if (c.empty()) {
                g_error = "A code is a word and four numbers, like TIGER-4821.";
                InvalidateRect(g_wnd, nullptr, FALSE);
                SetFocus(g_code);
            } else {
                Begin(false, c);
            }
            break;
        }
        case COPY:
            if (Copy(g_view.code)) g_copied = GetTickCount64();
            Layout();
            break;
        case DETAILS: {
            std::string d = "Conviction Link 0.3, " + g_view.details + "\n" + g_view.problem;
            if (Copy(d)) g_copied = GetTickCount64();
            Layout();
            break;
        }
        case PLAY: ShellExecuteW(g_wnd, L"open", L"steam://rungameid/33220", nullptr, nullptr, SW_SHOWNORMAL); break;
        case AGAIN:
            // The game may still be open after a drop. It started with the link running, so it can stay open.
            g_ignoreGame |= g_view.lost;
            Leave();
            break;
        case BACK:
            if (g_screen == LIVE && g_view.phase == CONNECTED && g_game &&
                MessageBoxW(g_wnd, L"This ends your match. Disconnect?", L"Conviction Link", MB_OKCANCEL | MB_ICONQUESTION) != IDOK)
                break;
            g_ignoreGame |= g_view.phase == CONNECTED && g_screen == LIVE;
            Leave();
            break;
    }
}

void Tick() {
    static ULONGLONG looked = 0;
    if (GetTickCount64() - looked > 1500) {
        looked = GetTickCount64();
        bool was = g_game;
        g_game = GameRunning();
        if (!g_game) g_ignoreGame = false;
        if (was != g_game) {
            Layout();
            InvalidateRect(g_wnd, nullptr, FALSE);
        }
    }
    if (g_screen == STOPPING && (!g_session || g_session->Done())) {
        g_session.reset();
        SetTimer(g_wnd, 1, 200, nullptr);
        if (g_closing) DestroyWindow(g_wnd);
        else Show(HOME);
        return;
    }
    if (g_screen == STUCK) Layout();  // the COPIED label
    if (g_screen != LIVE) return;
    View v = g_session->Get();
    bool newPhase = v.phase != g_view.phase;
    bool changed = newPhase || v.seconds != g_view.seconds || v.ping != g_view.ping || v.relayed != g_view.relayed;
    g_view = v;
    if (newPhase && v.phase == SHARING && Copy(v.code)) g_copied = GetTickCount64();
    if (newPhase && v.phase == ENDED) {
        g_copied = 0;
        Show(STUCK);
    } else if (newPhase) {
        Show(LIVE);
    } else {
        Layout();
        if (changed) InvalidateRect(g_wnd, nullptr, FALSE);
    }
    if (newPhase && (v.phase == CONNECTED || v.phase == ENDED) && GetForegroundWindow() != g_wnd) {
        FLASHWINFO f{sizeof(f), g_wnd, FLASHW_TRAY | FLASHW_TIMERNOFG, 0, 0};
        FlashWindowEx(&f);
    }
}

LRESULT CALLBACK ButtonProc(HWND h, UINT m, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    int id = GetDlgCtrlID(h);
    if (m == WM_MOUSEMOVE && g_hot != id) {
        g_hot = id;
        TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, h, 0};
        TrackMouseEvent(&t);
        InvalidateRect(h, nullptr, FALSE);
    } else if (m == WM_MOUSELEAVE) {
        if (g_hot == id) g_hot = 0;
        InvalidateRect(h, nullptr, FALSE);
    } else if (m == WM_SETCURSOR) {
        SetCursor(LoadCursor(nullptr, IDC_HAND));
        return TRUE;
    }
    return DefSubclassProc(h, m, w, l);
}

void Fonts() {
    if (g_editFont) DeleteObject(g_editFont);
    g_editFont = CreateFontW(-S(28), 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Bahnschrift");
    SendMessage(g_code, WM_SETFONT, (WPARAM)g_editFont, TRUE);
}

LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    switch (m) {
        case WM_COMMAND:
            if (LOWORD(w) == IDCANCEL) {
                if (g_screen == TYPE) Press(BACK);
            } else if (LOWORD(w) == IDOK) {
                if (g_screen == TYPE) Press(CONNECT);
            } else if (LOWORD(w) == CODE && HIWORD(w) == EN_CHANGE && !g_error.empty()) {
                g_error.clear();
                InvalidateRect(h, nullptr, FALSE);
            } else if (HIWORD(w) == BN_CLICKED && l && LOWORD(w) != CODE) {
                Press(LOWORD(w));
            }
            return 0;
        case WM_TIMER: Tick(); return 0;
        case WM_DRAWITEM: DrawButton(*(DRAWITEMSTRUCT*)l); return TRUE;
        case WM_CTLCOLOREDIT:
            SetTextColor((HDC)w, RGB(240, 240, 238));
            SetBkColor((HDC)w, RGB(28, 30, 33));
            return (LRESULT)g_editBack;
        case WM_ERASEBKGND: return 1;
        case WM_PRINTCLIENT:
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = m == WM_PAINT ? BeginPaint(h, &ps) : (HDC)w;
            RECT r;
            GetClientRect(h, &r);
            gp::Bitmap bmp(r.right, r.bottom);
            {
                gp::Graphics g(&bmp);
                Draw(g);
            }
            gp::Graphics(dc).DrawImage(&bmp, 0, 0, r.right, r.bottom);
            if (m == WM_PAINT) EndPaint(h, &ps);
            return 0;
        }
        case WM_DPICHANGED: {
            g_scale = HIWORD(w) / 96.f;
            RECT* r = (RECT*)l;
            SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
            Fonts();
            Layout();
            InvalidateRect(h, nullptr, TRUE);
            return 0;
        }
        case WM_CLOSE:
            if (g_screen == LIVE && g_view.phase == CONNECTED &&
                MessageBoxW(h, L"This disconnects you from your partner. Close Conviction Link?", L"Conviction Link",
                            MB_OKCANCEL | MB_ICONQUESTION) != IDOK)
                return 0;
            g_closing = true;
            if (!g_session) DestroyWindow(h);
            else Leave();
            return 0;
        case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, wchar_t*, int show) {
    std::string peer = "127.77.0.2", game = "127.0.0.1";
    for (int i = 1; i < __argc; ++i) {  // for tests
        std::wstring wa = __wargv[i], wn = i + 1 < __argc ? __wargv[i + 1] : L"";
        std::string n;
        for (wchar_t c : wn) n += (char)c;
        if (wa == L"--no-stun") g_opt.stun = false;
        else if (wa == L"--no-clip") g_clipFile = n, ++i;
        else if (wa == L"--relay-only") g_opt.relayOnly = true;
        else if (wa == L"--server") g_opt.server = n, ++i;
        else if (wa == L"--peer-ip") peer = n, ++i;
        else if (wa == L"--game-ip") game = n, ++i;
    }
    g_canRun = OpenPorts(peer.c_str(), game.c_str(), g_note);
    ULONG_PTR token;
    gp::GdiplusStartupInput si;
    gp::GdiplusStartup(&token, &si, nullptr);
    g_editBack = CreateSolidBrush(RGB(28, 30, 33));

    WNDCLASSEXW c{sizeof(c)};
    c.lpfnWndProc = WndProc;
    c.hInstance = inst;
    c.hIcon = LoadIcon(inst, MAKEINTRESOURCE(1));
    c.hCursor = LoadCursor(nullptr, IDC_ARROW);
    c.lpszClassName = L"ConvictionLink";
    RegisterClassExW(&c);
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    g_wnd = CreateWindowExW(WS_EX_CONTROLPARENT, c.lpszClassName, L"Conviction Link", style, CW_USEDEFAULT, CW_USEDEFAULT, 100, 100,
                            nullptr, nullptr, inst, nullptr);
    BOOL dark = TRUE;
    DwmSetWindowAttribute(g_wnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
    UINT dpi = GetDpiForWindow(g_wnd);
    g_scale = dpi / 96.f;
    RECT r{0, 0, S(520), S(392)};
    AdjustWindowRectExForDpi(&r, style, FALSE, WS_EX_CONTROLPARENT, dpi);
    SetWindowPos(g_wnd, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    g_code = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_TABSTOP | ES_UPPERCASE | ES_CENTER | ES_AUTOHSCROLL, 0, 0, 10, 10, g_wnd,
                             (HMENU)CODE, inst, nullptr);
    SendMessage(g_code, EM_SETLIMITTEXT, 30, 0);
    for (int id = HOST; id <= DETAILS; ++id) {
        HWND b = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 10, 10, g_wnd, (HMENU)(INT_PTR)id, inst, nullptr);
        SetWindowSubclass(b, ButtonProc, 1, 0);
    }
    Fonts();
    g_game = GameRunning();
    Show(HOME);
    ShowWindow(g_wnd, show);
    SetTimer(g_wnd, 1, 200, nullptr);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
        if (!IsDialogMessageW(g_wnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    gp::GdiplusShutdown(token);
    return 0;
}
