// SwiftSnip: screen snips with preset regions. A rustyfiles add-on. MIT licence.
// No network code. Screenshots go to the Screenshots folder and the clipboard.
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <windowsx.h>
#include <objidl.h>
#include <shlobj.h>
#include <shellapi.h>
#include <gdiplus.h>
#include <algorithm>
#include <string>
#include <vector>
#include <cstdio>

using std::wstring;

namespace {

struct Hotkey { UINT mods = 0, vk = 0; };
struct Preset { wstring name; int x1 = 0, y1 = 0, x2 = 400, y2 = 300; Hotkey key; };

std::vector<Preset> presets;
Hotkey snipKey{MOD_CONTROL | MOD_SHIFT, 'S'};
bool useWinShiftS = true;   // preset keys work after Windows' Win+Shift+S
bool flashOutline = true;   // blue outline after a snip
bool background = true;     // stay in the tray when the window is closed
bool snipPending = false;   // "Snip now" is waiting for the window to go

HINSTANCE inst;
HWND hMain, hSettings, hOverlay, hOutline;
HHOOK hook;
wstring dataDir, mainClass;

const UINT CMD_SETTINGS = 1, CMD_SNIP = 2, CMD_QUIT = 3;
const int ID_SNIP = 1;          // hotkey ids: snip mode, then presets from 100
const int ID_PRESET0 = 100;
const size_t MAX_PRESETS = 20;

// ---------- settings file ----------

wstring env(const wchar_t* n) {
    wchar_t b[32768];
    DWORD len = GetEnvironmentVariableW(n, b, 32768);
    return len && len < 32768 ? wstring(b, len) : L"";
}

wstring iniPath() { return dataDir + L"\\settings.ini"; }

int iniInt(const wchar_t* s, const wchar_t* k, int d) {
    wchar_t b[32];
    GetPrivateProfileStringW(s, k, L"", b, 32, iniPath().c_str());
    return b[0] ? _wtoi(b) : d;
}

void load() {
    presets.clear();
    snipKey.mods = iniInt(L"general", L"mods", MOD_CONTROL | MOD_SHIFT);
    snipKey.vk = iniInt(L"general", L"vk", 'S');
    useWinShiftS = iniInt(L"general", L"chord", 1) != 0;
    flashOutline = iniInt(L"general", L"flash", 1) != 0;
    background = iniInt(L"general", L"background", 1) != 0;
    int n = std::min<int>(std::max(iniInt(L"general", L"count", 0), 0), MAX_PRESETS);
    for (int i = 0; i < n; i++) {
        wstring s = L"preset" + std::to_wstring(i);
        Preset p;
        wchar_t name[128];
        GetPrivateProfileStringW(s.c_str(), L"name", L"Preset", name, 128, iniPath().c_str());
        p.name = name;
        p.x1 = iniInt(s.c_str(), L"x1", 0);
        p.y1 = iniInt(s.c_str(), L"y1", 0);
        p.x2 = iniInt(s.c_str(), L"x2", 400);
        p.y2 = iniInt(s.c_str(), L"y2", 300);
        p.key.mods = iniInt(s.c_str(), L"mods", 0);
        p.key.vk = iniInt(s.c_str(), L"vk", 0);
        presets.push_back(p);
    }
}

void save() {
    // UTF-16 with BOM, so preset names in any language survive.
    wstring out = L"\xFEFF";
    auto line = [&](const wstring& k, const wstring& v) { out += k + L"=" + v + L"\r\n"; };
    auto num = [&](const wchar_t* k, int v) { line(k, std::to_wstring(v)); };
    out += L"[general]\r\n";
    num(L"mods", snipKey.mods);
    num(L"vk", snipKey.vk);
    num(L"chord", useWinShiftS);
    num(L"flash", flashOutline);
    num(L"background", background);
    num(L"count", (int)presets.size());
    for (size_t i = 0; i < presets.size(); i++) {
        const Preset& p = presets[i];
        out += L"[preset" + std::to_wstring(i) + L"]\r\n";
        line(L"name", p.name);
        num(L"x1", p.x1); num(L"y1", p.y1); num(L"x2", p.x2); num(L"y2", p.y2);
        num(L"mods", p.key.mods); num(L"vk", p.key.vk);
    }
    wstring tmp = iniPath() + L".tmp";
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    DWORD written = 0, bytes = (DWORD)(out.size() * sizeof(wchar_t));
    bool ok = WriteFile(f, out.data(), bytes, &written, nullptr) && written == bytes;
    CloseHandle(f);
    if (ok) MoveFileExW(tmp.c_str(), iniPath().c_str(), MOVEFILE_REPLACE_EXISTING);
}

// ---------- appearance (rustyfiles look.json) ----------

struct Look {
    COLORREF window = RGB(32, 32, 32), card = RGB(44, 44, 44), text = RGB(240, 240, 240),
             dim = RGB(180, 180, 180), border = RGB(70, 70, 70), accent = RGB(41, 160, 255),
             accentText = RGB(0, 0, 0);
    wstring font = L"Segoe UI";
    int textPercent = 100;
    bool dark = true;
} look;
FILETIME lookTime{};
HBRUSH brWindow, brCard;
HFONT font, bigFont;
UINT dpi = 96;

int S(int v) { return MulDiv(v, dpi, 96); }

wstring lookPath() {
    wstring p = env(L"RUSTYFILES_LOOK");
    if (!p.empty()) return p;
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    wstring r = exe;
    for (int i = 0; i < 3; i++) {
        size_t at = r.find_last_of(L"\\/");
        if (at == wstring::npos) return L"";
        r.resize(at);
    }
    return r + L"\\look.json";
}

wstring jsonString(const wstring& j, const wchar_t* key) {
    size_t at = j.find(L"\"" + wstring(key) + L"\"");
    if (at == wstring::npos) return L"";
    at = j.find(L':', at);
    if (at == wstring::npos) return L"";
    at = j.find_first_not_of(L" \r\n\t", at + 1);
    if (at == wstring::npos) return L"";
    if (j[at] == L'"') {
        size_t end = j.find(L'"', at + 1);
        return end == wstring::npos ? L"" : j.substr(at + 1, end - at - 1);
    }
    return j.substr(at, j.find_first_of(L",}\r\n", at) - at);
}

COLORREF colour(const wstring& s, COLORREF under, COLORREF fallback) {
    if (s.size() != 7 && s.size() != 9) return fallback;
    unsigned r = 0, g = 0, b = 0, a = 255;
    if (swscanf(s.c_str(), L"#%2x%2x%2x%2x", &r, &g, &b, &a) < 3) return fallback;
    auto mix = [a](unsigned top, unsigned low) { return (top * a + low * (255 - a)) / 255; };
    return RGB(mix(r, GetRValue(under)), mix(g, GetGValue(under)), mix(b, GetBValue(under)));
}

void readLook() {
    HANDLE f = CreateFileW(lookPath().c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    GetFileTime(f, nullptr, nullptr, &lookTime);
    char buf[32768];
    DWORD n = 0;
    ReadFile(f, buf, sizeof buf, &n, nullptr);
    CloseHandle(f);
    int len = MultiByteToWideChar(CP_UTF8, 0, buf, n, nullptr, 0);
    wstring j(len, 0);
    MultiByteToWideChar(CP_UTF8, 0, buf, n, &j[0], len);
    size_t at = j.find(L"\"colors\"");
    if (at == wstring::npos) return;   // keep the last good look
    wstring c = j.substr(at);
    look.dark = jsonString(j, L"theme") != L"light";
    COLORREF base = look.dark ? RGB(28, 28, 28) : RGB(243, 243, 243);
    look.window = colour(jsonString(c, L"window"), base, base);
    look.card = colour(jsonString(c, L"card"), look.window, look.card);
    look.text = colour(jsonString(c, L"text"), look.window, look.text);
    look.dim = colour(jsonString(c, L"text_secondary"), look.window, look.dim);
    look.border = colour(jsonString(c, L"border"), look.card, look.border);
    look.accent = colour(jsonString(c, L"accent"), look.window, look.accent);
    look.accentText = colour(jsonString(c, L"accent_text"), look.accent, look.accentText);
    wstring fn = jsonString(j, L"font");
    if (!fn.empty() && fn.size() < LF_FACESIZE) look.font = fn;
    int tp = _wtoi(jsonString(j, L"text_percent").c_str());
    if (tp >= 50 && tp <= 200) look.textPercent = tp;
}

bool lookChanged() {
    WIN32_FILE_ATTRIBUTE_DATA d;
    return GetFileAttributesExW(lookPath().c_str(), GetFileExInfoStandard, &d) &&
           CompareFileTime(&d.ftLastWriteTime, &lookTime) != 0;
}

void makeResources() {
    if (brWindow) DeleteObject(brWindow);
    if (brCard) DeleteObject(brCard);
    if (font) DeleteObject(font);
    if (bigFont) DeleteObject(bigFont);
    brWindow = CreateSolidBrush(look.window);
    brCard = CreateSolidBrush(look.card);
    int h = -MulDiv(S(14), look.textPercent, 100);
    font = CreateFontW(h, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0,
                       look.font.c_str());
    bigFont = CreateFontW(h * 4 / 3, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                          CLEARTYPE_QUALITY, 0, look.font.c_str());
}

// ---------- hotkeys ----------

wstring keyName(Hotkey k) {
    if (!k.vk) return L"None";
    wstring s;
    if (k.mods & MOD_WIN) s += L"Win+";
    if (k.mods & MOD_CONTROL) s += L"Ctrl+";
    if (k.mods & MOD_ALT) s += L"Alt+";
    if (k.mods & MOD_SHIFT) s += L"Shift+";
    if (k.vk == VK_SNAPSHOT) return s + L"PrintScreen";
    UINT sc = MapVirtualKeyW(k.vk, MAPVK_VK_TO_VSC);
    LONG lp = sc << 16;
    if ((k.vk >= VK_PRIOR && k.vk <= VK_DOWN) || k.vk == VK_INSERT || k.vk == VK_DELETE)
        lp |= 1 << 24;
    wchar_t b[64] = L"";
    GetKeyNameTextW(lp, b, 64);
    return s + (b[0] ? wstring(b) : L"Key " + std::to_wstring(k.vk));
}

bool down(int vk) { return GetKeyState(vk) < 0; }

// A key that may be taken from the whole system. A plain letter may not (it would stop typing):
// it works only while a snip screen opened with Win+Shift+S is up.
bool global(Hotkey k) {
    return (k.mods & (MOD_CONTROL | MOD_ALT | MOD_WIN)) || (k.vk >= VK_F1 && k.vk <= VK_F24) ||
           k.vk == VK_SNAPSHOT || k.vk == VK_PAUSE;
}

// Turns a key press into a hotkey. Preset keys may be plain letters; the snip mode key may not.
bool readHotkey(WPARAM vk, Hotkey& out, bool plain) {
    if (vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU || vk == VK_LWIN || vk == VK_RWIN)
        return false;
    UINT m = 0;
    if (down(VK_CONTROL)) m |= MOD_CONTROL;
    if (down(VK_MENU)) m |= MOD_ALT;
    if (down(VK_SHIFT)) m |= MOD_SHIFT;
    if (down(VK_LWIN) || down(VK_RWIN)) m |= MOD_WIN;
    if (vk == VK_RETURN || vk == VK_TAB || vk == VK_ESCAPE) return false;
    Hotkey k{m, (UINT)vk};
    if (!plain && !global(k)) return false;
    out = k;
    return true;
}

bool same(Hotkey a, Hotkey b) { return a.vk && a.vk == b.vk && a.mods == b.mods; }

// Removes a combination from every other owner, so one key does one thing.
void claim(Hotkey k, int owner /* -1: snip mode */) {
    if (owner != -1 && same(snipKey, k)) snipKey = Hotkey{};
    for (int i = 0; i < (int)presets.size(); i++)
        if (i != owner && same(presets[i].key, k)) presets[i].key = Hotkey{};
}

void unregisterKeys() {
    UnregisterHotKey(hMain, ID_SNIP);
    for (size_t i = 0; i < MAX_PRESETS; i++) UnregisterHotKey(hMain, ID_PRESET0 + (int)i);
}

LRESULT CALLBACK keyHook(int code, WPARAM wp, LPARAM lp);

// Returns the names of combinations another program already holds.
wstring registerKeys() {
    unregisterKeys();
    wstring failed;
    auto reg = [&](int id, Hotkey k) {
        if (k.vk && !RegisterHotKey(hMain, id, k.mods | MOD_NOREPEAT, k.vk))
            failed += (failed.empty() ? L"" : L", ") + keyName(k);
    };
    reg(ID_SNIP, snipKey);
    for (size_t i = 0; i < presets.size(); i++)
        if (global(presets[i].key)) reg(ID_PRESET0 + (int)i, presets[i].key);
    if (useWinShiftS && !hook) hook = SetWindowsHookExW(WH_KEYBOARD_LL, keyHook, inst, 0);
    if (!useWinShiftS && hook) { UnhookWindowsHookEx(hook); hook = nullptr; }
    return failed;
}

const UINT WM_TRAY = WM_APP + 5;
bool trayShown = false;

// The tray icon is there exactly while SwiftSnip is allowed to run in the background.
void updateTray(bool wanted) {
    NOTIFYICONDATAW n{};
    n.cbSize = sizeof n;
    n.hWnd = hMain;
    n.uID = 1;
    if (!wanted) {
        if (trayShown) Shell_NotifyIconW(NIM_DELETE, &n);
        trayShown = false;
        return;
    }
    if (trayShown) return;
    n.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    n.uCallbackMessage = WM_TRAY;
    n.hIcon = (HICON)LoadImageW(inst, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON),
                                LR_SHARED);
    wcscpy(n.szTip, L"SwiftSnip");
    trayShown = Shell_NotifyIconW(NIM_ADD, &n);
}

void quitIfIdle() {
    if (!background && !hSettings && !hOverlay && !hOutline && !snipPending) DestroyWindow(hMain);
}

// ---------- outline (live preview and capture flash) ----------

RECT rectOf(int x1, int y1, int x2, int y2) {
    return RECT{std::min(x1, x2), std::min(y1, y2), std::max(x1, x2), std::max(y1, y2)};
}

LRESULT CALLBACK outlineProc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_NCHITTEST: return HTTRANSPARENT;
    case WM_TIMER: DestroyWindow(h); return 0;
    case WM_DESTROY: hOutline = nullptr; PostMessageW(hMain, WM_APP + 2, 0, 0); return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        RECT r;
        GetClientRect(h, &r);
        HBRUSH accent = CreateSolidBrush(look.accent);
        FillRect(dc, &r, accent);
        InflateRect(&r, -3, -3);
        HBRUSH key = CreateSolidBrush(RGB(255, 0, 255));
        FillRect(dc, &r, key);
        DeleteObject(accent);
        DeleteObject(key);
        EndPaint(h, &ps);
        return 0;
    }
    }
    return DefWindowProcW(h, m, wp, lp);
}

// The border is drawn just outside the region, so it is never part of the picture.
void showOutline(RECT r, UINT ms) {
    if (r.right <= r.left || r.bottom <= r.top) {
        if (hOutline) DestroyWindow(hOutline);
        return;
    }
    InflateRect(&r, 3, 3);
    if (!hOutline) {
        hOutline = CreateWindowExW(WS_EX_TOPMOST | WS_EX_LAYERED | WS_EX_TRANSPARENT |
                                       WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
                                   L"SwiftSnipOutline", L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr,
                                   inst, nullptr);
        SetLayeredWindowAttributes(hOutline, RGB(255, 0, 255), 255, LWA_COLORKEY);
    }
    KillTimer(hOutline, 1);
    SetWindowPos(hOutline, HWND_TOPMOST, r.left, r.top, r.right - r.left, r.bottom - r.top,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(hOutline, nullptr, TRUE);
    if (ms) SetTimer(hOutline, 1, ms, nullptr);
}

// ---------- capture and save ----------

HBITMAP grab(RECT r) {
    int w = r.right - r.left, h = r.bottom - r.top;
    HDC screen = GetDC(nullptr), mem = CreateCompatibleDC(screen);
    HBITMAP bmp = CreateCompatibleBitmap(screen, w, h);
    if (bmp) {
        HGDIOBJ old = SelectObject(mem, bmp);
        BitBlt(mem, 0, 0, w, h, screen, r.left, r.top, SRCCOPY | CAPTUREBLT);
        SelectObject(mem, old);
    }
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return bmp;
}

wstring screenshotsDir() {
    PWSTR p = nullptr;
    wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Screenshots, KF_FLAG_CREATE, nullptr, &p)) && p)
        dir = p;
    CoTaskMemFree(p);
    if (dir.empty()) {
        dir = env(L"USERPROFILE") + L"\\Pictures";
        CreateDirectoryW(dir.c_str(), nullptr);
        dir += L"\\Screenshots";
        CreateDirectoryW(dir.c_str(), nullptr);
    }
    return dir;
}

bool savePng(HBITMAP bmp) {
    const CLSID png = {0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0, 0, 0xf8, 0x1e, 0xf3, 0x2e}};
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t name[80];
    swprintf(name, 80, L"\\SwiftSnip %04d-%02d-%02d %02d-%02d-%02d-%03d.png", t.wYear, t.wMonth,
             t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    Gdiplus::Bitmap image(bmp, nullptr);
    return image.Save((screenshotsDir() + name).c_str(), &png, nullptr) == Gdiplus::Ok;
}

void copyToClipboard(HBITMAP bmp) {
    BITMAP b;
    GetObjectW(bmp, sizeof b, &b);
    BITMAPINFOHEADER h = {sizeof h, b.bmWidth, b.bmHeight, 1, 32, BI_RGB};
    SIZE_T bytes = (SIZE_T)b.bmWidth * b.bmHeight * 4;
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, sizeof h + bytes);
    if (!mem) return;
    char* p = (char*)GlobalLock(mem);
    memcpy(p, &h, sizeof h);
    HDC dc = GetDC(nullptr);
    GetDIBits(dc, bmp, 0, b.bmHeight, p + sizeof h, (BITMAPINFO*)&h, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    GlobalUnlock(mem);
    if (OpenClipboard(hMain)) {
        EmptyClipboard();
        if (!SetClipboardData(CF_DIB, mem)) GlobalFree(mem);
        CloseClipboard();
    } else {
        GlobalFree(mem);
    }
}

// Writing a PNG takes a moment, so it happens beside the window thread.
std::vector<HANDLE> savers;

DWORD WINAPI saveThread(LPVOID arg) {
    HBITMAP bmp = (HBITMAP)arg;
    CoInitialize(nullptr);
    if (!savePng(bmp))
        MessageBoxW(nullptr, L"The snip is on the clipboard, but it could not be saved to the "
                             L"Screenshots folder.", L"SwiftSnip", MB_ICONWARNING | MB_TOPMOST);
    DeleteObject(bmp);
    CoUninitialize();
    return 0;
}

void deliver(HBITMAP bmp) {
    if (!bmp) return;
    copyToClipboard(bmp);
    for (size_t i = savers.size(); i-- > 0;)
        if (WaitForSingleObject(savers[i], 0) == WAIT_OBJECT_0) {
            CloseHandle(savers[i]);
            savers.erase(savers.begin() + i);
        }
    if (HANDLE t = CreateThread(nullptr, 0, saveThread, bmp, 0, nullptr)) savers.push_back(t);
    else saveThread(bmp);
}

RECT virtualScreen() {
    int x = GetSystemMetrics(SM_XVIRTUALSCREEN), y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    return RECT{x, y, x + GetSystemMetrics(SM_CXVIRTUALSCREEN),
                y + GetSystemMetrics(SM_CYVIRTUALSCREEN)};
}

// Cuts a part out of a picture; r is in the picture's own coordinates.
HBITMAP crop(HBITMAP from, RECT r) {
    int w = r.right - r.left, h = r.bottom - r.top;
    HDC screen = GetDC(nullptr), a = CreateCompatibleDC(screen), b = CreateCompatibleDC(screen);
    HBITMAP out = CreateCompatibleBitmap(screen, w, h);
    HGDIOBJ oa = SelectObject(a, from), ob = SelectObject(b, out);
    BitBlt(b, 0, 0, w, h, a, r.left, r.top, SRCCOPY);
    SelectObject(a, oa);
    SelectObject(b, ob);
    DeleteDC(a);
    DeleteDC(b);
    ReleaseDC(nullptr, screen);
    return out;
}

void snipPreset(int i) {
    if (i < 0 || i >= (int)presets.size() || hOverlay) return;
    const Preset& p = presets[i];
    RECT r = rectOf(p.x1, p.y1, p.x2, p.y2), v = virtualScreen(), c;
    if (!IntersectRect(&c, &r, &v)) {
        MessageBoxW(nullptr, L"That preset is outside the screen. Check its corners.", L"SwiftSnip",
                    MB_ICONWARNING | MB_TOPMOST);
        return;
    }
    if (hOutline) DestroyWindow(hOutline);
    deliver(grab(c));
    if (flashOutline) showOutline(c, 350);
}

// ---------- Win+Shift+S, then a preset key ----------

const UINT WM_PICK = WM_APP + 4;
const ULONG_PTR OURS = 0x53574654;   // marks the key presses we send ourselves

struct Chord {
    HBITMAP frozen = nullptr;   // the screen as it was when Win+Shift+S went down
    RECT v{};
    bool armed = false, sawOverlay = false, mouseDown = false, sReleased = false;
    int picked = -1;
    RECT done{};   // the region already snipped, in screen coordinates
    POINT probe{};          // middle of the monitor in use
    HWND under = nullptr;   // the window there before the snip screen came up
    int escapes = 0;
    DWORD seenAt = 0, escAt = 0;
    wchar_t seen[160] = L"none";   // what was recognised as the snip screen, for last-snip.txt
    DWORD since = 0, pickedAt = 0;
    UINT swallowed = 0;
    POINT from{};
} chord;

bool snipToolInFront() {
    HWND w = GetForegroundWindow();
    DWORD pid = 0;
    if (!w || !GetWindowThreadProcessId(w, &pid)) return false;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return false;
    wchar_t path[MAX_PATH];
    DWORD n = MAX_PATH;
    bool yes = false;
    if (QueryFullProcessImageNameW(p, 0, path, &n)) {
        const wchar_t* name = wcsrchr(path, L'\\');
        name = name ? name + 1 : path;
        for (const wchar_t* e : {L"SnippingTool.exe", L"ScreenClippingHost.exe", L"ScreenSketch.exe"})
            if (!_wcsicmp(name, e)) yes = true;
    }
    CloseHandle(p);
    return yes;
}

HWND windowAt(POINT p) { return GetAncestor(WindowFromPoint(p), GA_ROOT); }

// Is Windows' snip screen up? Known program names are one sign. The other does not depend on
// names: a different window now covers the whole monitor.
bool snipScreenUp() {
    HWND w = windowAt(chord.probe);
    bool named = snipToolInFront();
    bool covers = false;
    if (w && w != chord.under && w != hOutline && w != hSettings) {
        MONITORINFO mi{sizeof mi};
        RECT r;
        if (GetMonitorInfoW(MonitorFromPoint(chord.probe, MONITOR_DEFAULTTONEAREST), &mi) &&
            GetWindowRect(w, &r))
            covers = r.left <= mi.rcMonitor.left && r.top <= mi.rcMonitor.top &&
                     r.right >= mi.rcMonitor.right && r.bottom >= mi.rcMonitor.bottom;
    }
    if ((named || covers) && !chord.seenAt) {
        chord.seenAt = GetTickCount();
        wchar_t cls[100] = L"";
        GetClassNameW(covers ? w : GetForegroundWindow(), cls, 100);
        swprintf(chord.seen, 160, L"%ls (%ls)", cls, named ? L"known program" : L"covers screen");
    }
    return named || covers;
}

void disarm() {
    KillTimer(hMain, 2);
    if (chord.frozen) DeleteObject(chord.frozen);
    UINT keep = chord.swallowed;
    chord = Chord{};
    chord.swallowed = keep;   // its release is still on the way
}

void arm() {
    disarm();
    chord.v = virtualScreen();
    chord.frozen = grab(chord.v);   // before Windows' own overlay is up
    if (!chord.frozen) return;
    chord.armed = true;
    POINT at;
    GetCursorPos(&at);
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST), &mi);
    chord.probe = POINT{(mi.rcMonitor.left + mi.rcMonitor.right) / 2,
                        (mi.rcMonitor.top + mi.rcMonitor.bottom) / 2};
    chord.under = windowAt(chord.probe);
    chord.since = GetTickCount();
    SetTimer(hMain, 2, 15, nullptr);
}

LRESULT CALLBACK keyHook(int code, WPARAM wp, LPARAM lp) {
    if (code != HC_ACTION) return CallNextHookEx(nullptr, code, wp, lp);
    auto* k = (KBDLLHOOKSTRUCT*)lp;
    if (k->dwExtraInfo == OURS) return CallNextHookEx(nullptr, code, wp, lp);
    bool up = wp == WM_KEYUP || wp == WM_SYSKEYUP;
    auto phys = [](int v) { return GetAsyncKeyState(v) < 0; };
    if (up) {
        if (k->vkCode == 'S') chord.sReleased = true;
        if (k->vkCode == chord.swallowed) { chord.swallowed = 0; return 1; }
    } else {
        if (k->vkCode == chord.swallowed) return 1;   // key repeat
        bool win = phys(VK_LWIN) || phys(VK_RWIN), shift = phys(VK_SHIFT), ctrl = phys(VK_CONTROL),
             alt = phys(VK_MENU);
        if (k->vkCode == 'S' && win && shift && !ctrl && !alt) {
            if ((!chord.armed || chord.picked >= 0) && !hOverlay) arm();
            // passed on: Windows opens its snip screen as usual
        } else if (chord.armed && chord.picked < 0) {
            if (k->vkCode == VK_ESCAPE) {
                disarm();
            } else if (k->vkCode != 'S' || chord.sReleased) {
                UINT m = (ctrl ? MOD_CONTROL : 0) | (alt ? MOD_ALT : 0) | (shift ? MOD_SHIFT : 0) |
                         (win ? MOD_WIN : 0);
                for (int i = 0; i < (int)presets.size(); i++) {
                    Hotkey h = presets[i].key;
                    // For a plain key, Win or Shift still held from the shortcut do not matter.
                    bool hit = h.vk == k->vkCode &&
                               (h.mods == m || (h.mods == 0 && !ctrl && !alt));
                    if (hit) {
                        chord.swallowed = h.vk;
                        chord.picked = i;
                        chord.pickedAt = GetTickCount();
                        PostMessageW(hMain, WM_PICK, 0, 0);   // outside the hook, at once
                        return 1;
                    }
                }
            }
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

// Snips the moment the key is pressed, from the picture already in memory.
void pickNow() {
    int i = chord.picked;
    if (i < 0 || i >= (int)presets.size() || !chord.frozen) { disarm(); return; }
    const Preset& p = presets[i];
    RECT r = rectOf(p.x1, p.y1, p.x2, p.y2), c;
    if (!IntersectRect(&c, &r, &chord.v)) {
        disarm();
        MessageBoxW(nullptr, L"That preset is outside the screen. Check its corners.", L"SwiftSnip",
                    MB_ICONWARNING | MB_TOPMOST);
        return;
    }
    RECT local = c;
    OffsetRect(&local, -chord.v.left, -chord.v.top);
    chord.done = c;
    deliver(crop(chord.frozen, local));
}

void sendEscape() {
    INPUT in[2] = {};
    in[0].type = in[1].type = INPUT_KEYBOARD;
    in[0].ki.wVk = in[1].ki.wVk = VK_ESCAPE;
    in[0].ki.dwExtraInfo = in[1].ki.dwExtraInfo = OURS;
    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(2, in, sizeof(INPUT));
}

// Times of the last shortcut snip, to track down delays. Holds no keys and no pictures.
void noteTimes(DWORD now) {
    HANDLE f = CreateFileW((dataDir + L"\\last-snip.txt").c_str(), GENERIC_WRITE, 0, nullptr,
                           CREATE_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    char text[512];
    int n = snprintf(text, sizeof text,
                     "ms after Win+Shift+S\r\nkey pressed: %lu\r\nsnip screen seen: %ld\r\n"
                     "first Esc: %lu\r\ndone: %lu\r\nEsc presses: %d\r\nseen as: %ls\r\n",
                     chord.pickedAt - chord.since,
                     chord.seenAt ? (long)(chord.seenAt - chord.since) : -1L,
                     chord.escAt - chord.since, now - chord.since, chord.escapes, chord.seen);
    DWORD written;
    if (n > 0) WriteFile(f, text, std::min<int>(n, sizeof text - 1), &written, nullptr);
    CloseHandle(f);
}

// Runs every 15 ms while armed.
void watchChord() {
    bool front = snipScreenUp();
    chord.sawOverlay |= front;
    DWORD now = GetTickCount();
    if (chord.picked >= 0) {
        // Close Windows' snip screen with Esc as soon as it is up and no modifier is held.
        for (int v : {VK_LWIN, VK_RWIN, VK_SHIFT, VK_CONTROL, VK_MENU})
            if (GetAsyncKeyState(v) < 0) return;
        static DWORD lastEsc;
        if (!chord.escapes) {
            if (!front && now - chord.since < 500) return;   // not up yet
            sendEscape();
            chord.escapes = 1;
            chord.escAt = lastEsc = now;
            if (flashOutline) showOutline(chord.done, 250);
        } else if (front) {   // still there, or it came up late: press again
            if (now - lastEsc >= 120 && chord.escapes < 4) {
                sendEscape();
                chord.escapes++;
                lastEsc = now;
            }
            if (now - chord.since > 4000) { noteTimes(now); disarm(); }
        } else if (chord.sawOverlay || now - chord.since > 1500) {
            noteTimes(now);
            disarm();
        }
        return;
    }
    // Stop listening when the snip screen goes, after a snip by mouse, or after a while.
    POINT at;
    GetCursorPos(&at);
    bool button = GetAsyncKeyState(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON) < 0;
    if (button && !chord.mouseDown) chord.from = at;
    bool dragged = !button && chord.mouseDown &&
                   (abs(at.x - chord.from.x) > 5 || abs(at.y - chord.from.y) > 5);
    chord.mouseDown = button;
    if (dragged || (chord.sawOverlay && !front) || now - chord.since > (chord.sawOverlay ? 30000u : 6000u))
        disarm();
}

// ---------- snip mode overlay ----------

struct Overlay {
    HBITMAP shot = nullptr, dimmed = nullptr;
    RECT v{}, sel{};          // v: screen coords; sel: overlay coords
    POINT start{};
    bool dragging = false, chosen = false, waitingKey = false;
    RECT btnSnip{}, btnSave{}, btnCancel{};
} ov;

void closeOverlay() {
    if (hOverlay) DestroyWindow(hOverlay);
}

void snipSelection() {
    HBITMAP out = crop(ov.shot, ov.sel);
    closeOverlay();
    deliver(out);
}

void button(HDC dc, RECT r, const wchar_t* text, bool primary) {
    HBRUSH b = CreateSolidBrush(primary ? look.accent : look.card);
    FillRect(dc, &r, b);
    DeleteObject(b);
    SetTextColor(dc, primary ? look.accentText : look.text);
    DrawTextW(dc, text, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

void paintOverlay(HDC target, int W, int H) {
    HDC dc = CreateCompatibleDC(target), src = CreateCompatibleDC(target);
    HBITMAP back = CreateCompatibleBitmap(target, W, H);
    HGDIOBJ oldBack = SelectObject(dc, back), oldSrc = SelectObject(src, ov.dimmed);
    BitBlt(dc, 0, 0, W, H, src, 0, 0, SRCCOPY);
    SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    RECT s = ov.sel;
    if (s.right > s.left && s.bottom > s.top) {
        SelectObject(src, ov.shot);
        BitBlt(dc, s.left, s.top, s.right - s.left, s.bottom - s.top, src, s.left, s.top, SRCCOPY);
        HBRUSH accent = CreateSolidBrush(look.accent);
        RECT f = s;
        InflateRect(&f, 1, 1);
        FrameRect(dc, &f, accent);
        InflateRect(&f, 1, 1);
        FrameRect(dc, &f, accent);
        DeleteObject(accent);
        wchar_t info[128];
        swprintf(info, 128, L"%ld, %ld  \x2192  %ld, %ld   (%ld \x00D7 %ld)", s.left + ov.v.left,
                 s.top + ov.v.top, s.right + ov.v.left, s.bottom + ov.v.top, s.right - s.left,
                 s.bottom - s.top);
        RECT t{s.left, s.top - S(28), s.left + S(340), s.top - S(4)};
        if (t.top < 0) OffsetRect(&t, 0, S(32));
        FillRect(dc, &t, brWindow);
        SetTextColor(dc, look.text);
        DrawTextW(dc, info, -1, &t, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    if (ov.chosen) {
        if (ov.waitingKey) {
            RECT m{ov.btnSnip.left, ov.btnSnip.top, ov.btnSnip.left + S(470), ov.btnSnip.bottom};
            button(dc, m, L"Press a key for this preset, such as X (Esc goes back)", true);
        } else {
            button(dc, ov.btnSnip, L"Snip (Enter)", true);
            button(dc, ov.btnSave, L"Save as preset (P)", false);
            button(dc, ov.btnCancel, L"Cancel (Esc)", false);
        }
    }
    BitBlt(target, 0, 0, W, H, dc, 0, 0, SRCCOPY);
    SelectObject(src, oldSrc);
    SelectObject(dc, oldBack);
    DeleteObject(back);
    DeleteDC(src);
    DeleteDC(dc);
}

// Puts the button bar under the selection, on a monitor that is really there.
void placeButtons() {
    RECT s = ov.sel;
    POINT p{s.left + ov.v.left, s.bottom + ov.v.top};
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &mi);
    RECT m = mi.rcMonitor;
    OffsetRect(&m, -ov.v.left, -ov.v.top);
    int w = S(480), h = S(34);
    int x = std::max<int>(m.left, std::min<int>(s.left, m.right - w));
    int y = s.bottom + S(8);
    if (y + h > m.bottom) y = s.top - h - S(36);
    if (y < m.top) y = std::max<int>(m.top, s.bottom - h - S(8));
    ov.btnSnip = RECT{x, y, x + S(130), y + h};
    ov.btnSave = RECT{x + S(138), y, x + S(328), y + h};
    ov.btnCancel = RECT{x + S(336), y, x + S(470), y + h};
}

void refreshSettings(int select);

void savePresetFromOverlay(Hotkey k) {
    if (presets.size() >= MAX_PRESETS) return;
    Preset p;
    p.name = L"Preset " + std::to_wstring(presets.size() + 1);
    p.x1 = ov.sel.left + ov.v.left;
    p.y1 = ov.sel.top + ov.v.top;
    p.x2 = ov.sel.right + ov.v.left;
    p.y2 = ov.sel.bottom + ov.v.top;
    p.key = k;
    claim(k, (int)presets.size());
    presets.push_back(p);
    save();
    RECT r = rectOf(p.x1, p.y1, p.x2, p.y2);
    closeOverlay();
    wstring failed = registerKeys();
    refreshSettings((int)presets.size() - 1);
    if (flashOutline) showOutline(r, 900);
    if (!failed.empty())
        MessageBoxW(nullptr, (L"Another program already uses: " + failed +
                              L"\nPick a different hotkey in SwiftSnip's settings.").c_str(),
                    L"SwiftSnip", MB_ICONWARNING | MB_TOPMOST);
}

LRESULT CALLBACK overlayProc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        paintOverlay(dc, ov.v.right - ov.v.left, ov.v.bottom - ov.v.top);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_SETCURSOR: SetCursor(LoadCursorW(nullptr, IDC_CROSS)); return TRUE;
    case WM_LBUTTONDOWN: {
        POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (ov.waitingKey) return 0;
        if (ov.chosen) {
            if (PtInRect(&ov.btnSnip, p)) { snipSelection(); return 0; }
            if (PtInRect(&ov.btnSave, p)) {
                ov.waitingKey = true;
                unregisterKeys();
                InvalidateRect(h, nullptr, FALSE);
                return 0;
            }
            if (PtInRect(&ov.btnCancel, p)) { closeOverlay(); return 0; }
        }
        ov.start = p;
        ov.sel = RECT{p.x, p.y, p.x, p.y};
        ov.dragging = true;
        ov.chosen = false;
        SetCapture(h);
        InvalidateRect(h, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSEMOVE:
        if (ov.dragging) {
            ov.sel = rectOf(ov.start.x, ov.start.y, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONUP:
        if (ov.dragging) {
            ov.dragging = false;
            ReleaseCapture();
            ov.chosen = ov.sel.right - ov.sel.left > 2 && ov.sel.bottom - ov.sel.top > 2;
            if (ov.chosen) placeButtons();
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    case WM_RBUTTONUP: closeOverlay(); return 0;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
    case WM_KEYUP:
    case WM_SYSKEYUP: {
        bool up = m == WM_KEYUP || m == WM_SYSKEYUP;
        if (up != (wp == VK_SNAPSHOT)) return 0;   // PrintScreen only reports release
        if (wp == VK_ESCAPE) {
            if (ov.waitingKey) {
                ov.waitingKey = false;
                registerKeys();
                InvalidateRect(h, nullptr, FALSE);
            } else {
                closeOverlay();
            }
        } else if (ov.waitingKey) {
            Hotkey k;
            if (readHotkey(wp, k, true)) savePresetFromOverlay(k);
        } else if (ov.chosen && wp == VK_RETURN) {
            snipSelection();
        } else if (ov.chosen && wp == 'P') {
            ov.waitingKey = true;
            unregisterKeys();
            InvalidateRect(h, nullptr, FALSE);
        }
        return 0;
    }
    case WM_DESTROY:
        DeleteObject(ov.shot);
        DeleteObject(ov.dimmed);
        hOverlay = nullptr;
        if (ov.waitingKey) registerKeys();
        ov = Overlay{};
        PostMessageW(hMain, WM_APP + 2, 0, 0);
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

void startOverlay() {
    if (hOverlay) return;
    if (hOutline) DestroyWindow(hOutline);
    if (lookChanged()) readLook();
    makeResources();
    ov = Overlay{};
    ov.v = virtualScreen();
    int W = ov.v.right - ov.v.left, H = ov.v.bottom - ov.v.top;
    ov.shot = grab(ov.v);
    ov.dimmed = grab(ov.v);
    if (!ov.shot || !ov.dimmed) return;
    HDC screen = GetDC(nullptr), mem = CreateCompatibleDC(screen), black = CreateCompatibleDC(screen);
    HBITMAP px = CreateCompatibleBitmap(screen, 1, 1);
    HGDIOBJ om = SelectObject(mem, ov.dimmed), ob = SelectObject(black, px);
    SetPixel(black, 0, 0, 0);
    BLENDFUNCTION bf = {AC_SRC_OVER, 0, 110, 0};
    AlphaBlend(mem, 0, 0, W, H, black, 0, 0, 1, 1, bf);
    SelectObject(mem, om);
    SelectObject(black, ob);
    DeleteObject(px);
    DeleteDC(mem);
    DeleteDC(black);
    ReleaseDC(nullptr, screen);
    hOverlay = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"SwiftSnipOverlay", L"SwiftSnip",
                               WS_POPUP | WS_VISIBLE, ov.v.left, ov.v.top, W, H, nullptr, nullptr,
                               inst, nullptr);
    SetForegroundWindow(hOverlay);
    SetFocus(hOverlay);
}

// ---------- settings window ----------

enum {
    C_LIST = 1000, C_NEW, C_DELETE, C_NAME, C_X1, C_Y1, C_X2, C_Y2, C_KEY, C_CLEARKEY,
    C_SNIPKEY, C_CLEARSNIP, C_WINS, C_STARTUP, C_FLASH, C_TRAY, C_SNIPNOW, C_QUIT
};
int current = -1;
bool filling = false;
int recording = 0;   // id of the hotkey button that is listening
wstring status;
WNDPROC buttonProc;

const wchar_t* RUNKEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

bool startsWithWindows() {
    return RegGetValueW(HKEY_CURRENT_USER, RUNKEY, L"SwiftSnip", RRF_RT_REG_SZ, nullptr, nullptr,
                        nullptr) == ERROR_SUCCESS;
}

void setStartup(bool on) {
    HKEY k;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, RUNKEY, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k,
                        nullptr))
        return;
    if (on) {
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        wstring cmd = L"\"" + wstring(exe) + L"\" --resident";
        RegSetValueExW(k, L"SwiftSnip", 0, REG_SZ, (const BYTE*)cmd.c_str(),
                       (DWORD)((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(k, L"SwiftSnip");
    }
    RegCloseKey(k);
}

HWND ctl(int id) { return GetDlgItem(hSettings, id); }

void setStatus(const wstring& s) {
    status = s;
    if (hSettings) InvalidateRect(hSettings, nullptr, TRUE);
}

void applyKeys() {
    wstring failed = registerKeys();
    setStatus(failed.empty() ? L"Saved." : L"Another program already uses: " + failed);
}

void preview() {
    if (current >= 0 && current < (int)presets.size() && IsWindowVisible(hSettings) &&
        !IsIconic(hSettings)) {
        const Preset& p = presets[current];
        showOutline(rectOf(p.x1, p.y1, p.x2, p.y2), 0);
    } else if (hOutline) {
        DestroyWindow(hOutline);
    }
}

void fillFields() {
    filling = true;
    bool has = current >= 0 && current < (int)presets.size();
    for (int id : {C_NAME, C_X1, C_Y1, C_X2, C_Y2, C_KEY, C_CLEARKEY, C_DELETE})
        EnableWindow(ctl(id), has);
    Preset p = has ? presets[current] : Preset{};
    SetWindowTextW(ctl(C_NAME), has ? p.name.c_str() : L"");
    int v[4] = {p.x1, p.y1, p.x2, p.y2};
    for (int i = 0; i < 4; i++)
        SetWindowTextW(ctl(C_X1 + i), has ? std::to_wstring(v[i]).c_str() : L"");
    SetWindowTextW(ctl(C_KEY), has ? keyName(p.key).c_str() : L"None");
    SetWindowTextW(ctl(C_SNIPKEY), keyName(snipKey).c_str());
    filling = false;
    InvalidateRect(hSettings, nullptr, TRUE);
    preview();
}

void fillList() {
    SendMessageW(ctl(C_LIST), LB_RESETCONTENT, 0, 0);
    for (auto& p : presets) SendMessageW(ctl(C_LIST), LB_ADDSTRING, 0, (LPARAM)p.name.c_str());
    SendMessageW(ctl(C_LIST), LB_SETCURSEL, current, 0);
}

void refreshSettings(int select) {
    if (!hSettings) return;
    current = select;
    fillList();
    fillFields();
}

void stopRecording() {
    if (!recording) return;
    recording = 0;
    applyKeys();
    fillFields();
}

// Hotkey buttons take every key while they are listening, Tab and Alt included.
LRESULT CALLBACK keyButtonProc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    int id = GetDlgCtrlID(h);
    if (recording == id) {
        if (m == WM_GETDLGCODE) return DLGC_WANTALLKEYS;
        if (m == WM_KEYDOWN || m == WM_SYSKEYDOWN || m == WM_KEYUP || m == WM_SYSKEYUP) {
            bool up = m == WM_KEYUP || m == WM_SYSKEYUP;
            if (up != (wp == VK_SNAPSHOT)) return 0;
            if (wp == VK_ESCAPE) { stopRecording(); return 0; }
            Hotkey k;
            if (readHotkey(wp, k, id != C_SNIPKEY)) {
                if (id == C_SNIPKEY) {
                    claim(k, -1);
                    snipKey = k;
                } else if (current >= 0) {
                    claim(k, current);
                    presets[current].key = k;
                }
                save();
                stopRecording();
            }
            return 0;
        }
        if (m == WM_SYSCHAR || m == WM_CHAR) return 0;
        if (m == WM_KILLFOCUS) stopRecording();
    }
    return CallWindowProcW(buttonProc, h, m, wp, lp);
}

void drawButton(const DRAWITEMSTRUCT* d) {
    int id = d->CtlID;
    bool primary = id == C_SNIPNOW || recording == id;
    HBRUSH bg = CreateSolidBrush(primary ? look.accent : look.card);
    RECT r = d->rcItem;
    bool check = id == C_WINS || id == C_STARTUP || id == C_FLASH || id == C_TRAY;
    FillRect(d->hDC, &r, check ? brWindow : bg);
    DeleteObject(bg);
    SetBkMode(d->hDC, TRANSPARENT);
    SelectObject(d->hDC, font);
    wchar_t text[128];
    GetWindowTextW(d->hwndItem, text, 128);
    SetTextColor(d->hDC, (d->itemState & ODS_DISABLED) ? look.dim
                         : (primary && !check)         ? look.accentText
                                                       : look.text);
    if (check) {
        bool on = id == C_WINS ? useWinShiftS : id == C_FLASH ? flashOutline
                  : id == C_TRAY ? background : startsWithWindows();
        RECT box{r.left + S(2), r.top + S(5), r.left + S(20), r.top + S(23)};
        HBRUSH fill = CreateSolidBrush(on ? look.accent : look.card);
        FillRect(d->hDC, &box, fill);
        DeleteObject(fill);
        HBRUSH edge = CreateSolidBrush(look.dim);
        FrameRect(d->hDC, &box, edge);
        DeleteObject(edge);
        if (on) {
            SetTextColor(d->hDC, look.accentText);
            DrawTextW(d->hDC, L"\x2713", 1, &box, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            SetTextColor(d->hDC, look.text);
        }
        r.left += S(28);
        DrawTextW(d->hDC, text, -1, &r, DT_VCENTER | DT_SINGLELINE);
    } else {
        DrawTextW(d->hDC, recording == id ? L"Press keys\x2026" : text, -1, &r,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    if (d->itemState & ODS_FOCUS) {
        HBRUSH ring = CreateSolidBrush(look.accent);
        FrameRect(d->hDC, &d->rcItem, ring);
        DeleteObject(ring);
    }
}

void label(HDC dc, const wchar_t* t, int x, int y, COLORREF c, HFONT f) {
    SelectObject(dc, f);
    SetTextColor(dc, c);
    TextOutW(dc, S(x), S(y), t, (int)wcslen(t));
}

LRESULT CALLBACK settingsProc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_ERASEBKGND: {
        RECT r;
        GetClientRect(h, &r);
        FillRect((HDC)wp, &r, brWindow);
        return 1;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(h, &ps);
        SetBkMode(dc, TRANSPARENT);
        label(dc, L"Presets", 16, 12, look.text, bigFont);
        label(dc, L"Name", 210, 48, look.dim, font);
        label(dc, L"Corner 1:  X", 210, 86, look.dim, font);
        label(dc, L"Y", 395, 86, look.dim, font);
        label(dc, L"Corner 2:  X", 210, 124, look.dim, font);
        label(dc, L"Y", 395, 124, look.dim, font);
        label(dc, L"Hotkey", 210, 162, look.dim, font);
        if (current >= 0 && current < (int)presets.size()) {
            const Preset& p = presets[current];
            RECT r = rectOf(p.x1, p.y1, p.x2, p.y2);
            wstring s = L"Size: " + std::to_wstring(r.right - r.left) + L" \x00D7 " +
                        std::to_wstring(r.bottom - r.top) + L" px (outlined on screen)";
            label(dc, s.c_str(), 210, 194, look.dim, font);
        }
        label(dc, L"Snip mode", 16, 232, look.text, bigFont);
        label(dc, L"Hotkey", 16, 270, look.dim, font);
        label(dc, status.c_str(), 16, 434, look.dim, font);
        EndPaint(h, &ps);
        return 0;
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
        SetTextColor((HDC)wp, look.text);
        SetBkColor((HDC)wp, look.card);
        return (LRESULT)brCard;
    case WM_CTLCOLORSTATIC:   // disabled edit boxes
        SetTextColor((HDC)wp, look.dim);
        SetBkColor((HDC)wp, look.card);
        return (LRESULT)brCard;
    case WM_DRAWITEM: drawButton((DRAWITEMSTRUCT*)lp); return TRUE;
    case WM_ACTIVATE: if (LOWORD(wp) != WA_INACTIVE) preview(); return 0;
    case WM_SIZE: preview(); return 0;
    case WM_TIMER:
        if (lookChanged()) {
            readLook();
            makeResources();
            EnumChildWindows(h, [](HWND c, LPARAM) -> BOOL {
                SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
                return TRUE;
            }, 0);
            RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
        }
        return 0;
    case WM_COMMAND: {
        int id = LOWORD(wp), code = HIWORD(wp);
        bool has = current >= 0 && current < (int)presets.size();
        if (id == C_LIST && code == LBN_SELCHANGE) {
            current = (int)SendMessageW(ctl(C_LIST), LB_GETCURSEL, 0, 0);
            fillFields();
        } else if (code == EN_CHANGE && !filling && has) {
            wchar_t b[128];
            GetWindowTextW((HWND)lp, b, 128);
            Preset& p = presets[current];
            if (id == C_NAME) {
                p.name = b;
                filling = true;
                fillList();
                filling = false;
            } else {
                wchar_t* end;
                long v = wcstol(b, &end, 10);
                if (end == b || *end) return 0;   // half typed, such as "-"
                v = std::max(-100000L, std::min(100000L, v));
                (id == C_X1 ? p.x1 : id == C_Y1 ? p.y1 : id == C_X2 ? p.x2 : p.y2) = (int)v;
                InvalidateRect(h, nullptr, TRUE);
                preview();
            }
            save();
        } else if (code == BN_CLICKED) {
            if (id == C_NEW && presets.size() < MAX_PRESETS) {
                Preset p;
                p.name = L"Preset " + std::to_wstring(presets.size() + 1);
                p.x1 = 100; p.y1 = 100; p.x2 = 500; p.y2 = 400;
                presets.push_back(p);
                save();
                refreshSettings((int)presets.size() - 1);
            } else if (id == C_DELETE && has) {
                presets.erase(presets.begin() + current);
                save();
                applyKeys();
                refreshSettings(std::min(current, (int)presets.size() - 1));
            } else if ((id == C_KEY && has) || id == C_SNIPKEY) {
                recording = id;
                unregisterKeys();
                SetFocus((HWND)lp);
                setStatus(L"Press the new hotkey, or Esc to keep the old one.");
            } else if (id == C_CLEARKEY && has) {
                presets[current].key = Hotkey{};
                save();
                applyKeys();
                fillFields();
            } else if (id == C_CLEARSNIP) {
                snipKey = Hotkey{};
                save();
                applyKeys();
                fillFields();
            } else if (id == C_WINS) {
                useWinShiftS = !useWinShiftS;
                save();
                applyKeys();
                InvalidateRect((HWND)lp, nullptr, TRUE);
            } else if (id == C_FLASH) {
                flashOutline = !flashOutline;
                save();
                InvalidateRect((HWND)lp, nullptr, TRUE);
            } else if (id == C_TRAY) {
                background = !background;
                if (!background) setStartup(false);   // starting hidden needs the tray
                save();
                updateTray(background);
                InvalidateRect(h, nullptr, TRUE);
                InvalidateRect(ctl(C_STARTUP), nullptr, TRUE);
                InvalidateRect((HWND)lp, nullptr, TRUE);
            } else if (id == C_STARTUP) {
                setStartup(!startsWithWindows());
                if (startsWithWindows() && !background) {
                    background = true;
                    save();
                    updateTray(true);
                    InvalidateRect(ctl(C_TRAY), nullptr, TRUE);
                }
                InvalidateRect((HWND)lp, nullptr, TRUE);
            } else if (id == C_SNIPNOW) {
                snipPending = true;
                SetTimer(hMain, 1, 200, nullptr);
                DestroyWindow(h);
            } else if (id == C_QUIT) {
                DestroyWindow(hMain);
            }
        }
        return 0;
    }
    case WM_CLOSE: DestroyWindow(h); return 0;
    case WM_DESTROY:
        hSettings = nullptr;
        if (recording) { recording = 0; registerKeys(); }
        if (hOutline) DestroyWindow(hOutline);
        PostMessageW(hMain, WM_APP + 2, 0, 0);
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

HWND make(const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id) {
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | style, S(x), S(y),
                             S(w), S(h), hSettings, (HMENU)(INT_PTR)id, inst, nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
    return c;
}

void showSettings() {
    if (hSettings) {
        ShowWindow(hSettings, SW_RESTORE);
        SetForegroundWindow(hSettings);
        preview();
        return;
    }
    readLook();
    HDC dc = GetDC(nullptr);
    dpi = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(nullptr, dc);
    makeResources();
    RECT r{0, 0, S(560), S(464)};
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    AdjustWindowRect(&r, style, FALSE);
    hSettings = CreateWindowExW(0, L"SwiftSnipSettings", L"SwiftSnip", style, CW_USEDEFAULT,
                                CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr, nullptr,
                                inst, nullptr);
    BOOL dark = look.dark;
    if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll")) {
        typedef HRESULT(WINAPI * Fn)(HWND, DWORD, LPCVOID, DWORD);
        if (auto set = (Fn)(void*)GetProcAddress(dwm, "DwmSetWindowAttribute"))
            set(hSettings, 20, &dark, sizeof dark);
        FreeLibrary(dwm);
    }
    make(L"LISTBOX", L"", LBS_NOTIFY | WS_VSCROLL | LBS_NOINTEGRALHEIGHT, 16, 44, 175, 134, C_LIST);
    auto btn = [](const wchar_t* t, int x, int y, int w, int id) {
        return make(L"BUTTON", t, BS_OWNERDRAW, x, y, w, 28, id);
    };
    btn(L"New", 16, 186, 84, C_NEW);
    btn(L"Delete", 107, 186, 84, C_DELETE);
    make(L"EDIT", L"", ES_AUTOHSCROLL, 300, 48, 244, 24, C_NAME);
    make(L"EDIT", L"", ES_AUTOHSCROLL, 300, 86, 85, 24, C_X1);
    make(L"EDIT", L"", ES_AUTOHSCROLL, 415, 86, 85, 24, C_Y1);
    make(L"EDIT", L"", ES_AUTOHSCROLL, 300, 124, 85, 24, C_X2);
    make(L"EDIT", L"", ES_AUTOHSCROLL, 415, 124, 85, 24, C_Y2);
    SendMessageW(ctl(C_NAME), EM_SETLIMITTEXT, 100, 0);
    HWND k1 = btn(L"None", 300, 158, 170, C_KEY);
    btn(L"Clear", 478, 158, 66, C_CLEARKEY);
    HWND k2 = btn(L"None", 100, 266, 200, C_SNIPKEY);
    btn(L"Clear", 308, 266, 66, C_CLEARSNIP);
    buttonProc = (WNDPROC)SetWindowLongPtrW(k1, GWLP_WNDPROC, (LONG_PTR)keyButtonProc);
    SetWindowLongPtrW(k2, GWLP_WNDPROC, (LONG_PTR)keyButtonProc);
    btn(L"Preset keys work after Win+Shift+S", 16, 300, 340, C_WINS);
    btn(L"Start with Windows", 16, 332, 200, C_STARTUP);
    btn(L"Show blue outline after a snip", 16, 364, 340, C_FLASH);
    btn(L"Keep running in the tray when closed", 16, 396, 340, C_TRAY);
    btn(L"Snip now", 430, 300, 114, C_SNIPNOW);
    btn(L"Quit", 430, 332, 114, C_QUIT);
    status = L"";
    current = presets.empty() ? -1 : 0;
    ShowWindow(hSettings, SW_SHOW);
    SetForegroundWindow(hSettings);
    refreshSettings(current);
    wstring failed = registerKeys();
    if (!failed.empty()) setStatus(L"Another program already uses: " + failed);
    SetTimer(hSettings, 1, 1000, nullptr);   // follow look.json while open
}

// ---------- the hidden main window ----------

void command(UINT c) {
    if (c == CMD_SETTINGS) showSettings();
    else if (c == CMD_SNIP) startOverlay();
    else if (c == CMD_QUIT) DestroyWindow(hMain);
}

LRESULT CALLBACK mainProc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    static const UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    if (m == taskbarCreated) {   // the taskbar restarted, so add the icon again
        trayShown = false;
        updateTray(background);
        return 0;
    }
    switch (m) {
    case WM_TRAY:
        if (lp == WM_LBUTTONUP) {
            showSettings();
        } else if (lp == WM_RBUTTONUP) {
            HMENU menu = CreatePopupMenu();
            AppendMenuW(menu, MF_STRING, CMD_SETTINGS, L"Settings");
            AppendMenuW(menu, MF_STRING, CMD_SNIP, L"Snip now");
            AppendMenuW(menu, MF_STRING, CMD_QUIT, L"Quit");
            POINT at;
            GetCursorPos(&at);
            SetForegroundWindow(h);   // so that the menu closes on a click elsewhere
            UINT c = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, at.x, at.y, 0, h, nullptr);
            DestroyMenu(menu);
            if (c) PostMessageW(h, WM_APP + 3, c, 0);
        }
        return 0;
    case WM_HOTKEY:
        if (wp == ID_SNIP) startOverlay();
        else snipPreset((int)wp - ID_PRESET0);
        return 0;
    case WM_APP + 2: quitIfIdle(); return 0;
    case WM_PICK: pickNow(); return 0;
    case WM_TIMER:
        if (wp == 2) { watchChord(); return 0; }
        KillTimer(h, 1);
        snipPending = false;
        startOverlay();
        quitIfIdle();
        return 0;
    case WM_COPYDATA: {   // a second launch hands over its command
        auto* d = (COPYDATASTRUCT*)lp;
        PostMessageW(h, WM_APP + 3, d->dwData, 0);
        return TRUE;
    }
    case WM_APP + 3: command((UINT)wp); return 0;
    case WM_DESTROY:
        unregisterKeys();
        updateTray(false);
        disarm();
        if (hook) UnhookWindowsHookEx(hook);
        if (hSettings) DestroyWindow(hSettings);
        if (hOverlay) DestroyWindow(hOverlay);
        if (hOutline) DestroyWindow(hOutline);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, wp, lp);
}

void registerClass(const wchar_t* name, WNDPROC proc) {
    WNDCLASSW c{};
    c.lpfnWndProc = proc;
    c.hInstance = inst;
    c.lpszClassName = name;
    c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    c.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    RegisterClassW(&c);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE hi, HINSTANCE, PWSTR, int) {
    inst = hi;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    UINT cmd = CMD_SETTINGS;
    bool resident = false, uninstall = false;
    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; i < argc; i++) {   // unknown arguments are ignored
        wstring a = argv[i];
        if (a == L"--snip") cmd = CMD_SNIP;
        else if (a == L"--resident") resident = true;
        else if (a == L"--uninstall") uninstall = true;
    }
    LocalFree(argv);

    wstring base = env(L"RUSTYFILES_CONFIG_DIR");
    if (base.empty()) base = env(L"APPDATA");
    dataDir = base + L"\\swiftsnip";
    // Test copies with their own data folder stay separate from the normal one.
    size_t hash = std::hash<wstring>{}(dataDir);
    mainClass = L"SwiftSnipMain" + std::to_wstring(hash);

    HANDLE mutex = CreateMutexW(nullptr, FALSE, (L"Local\\" + mainClass).c_str());
    bool running = GetLastError() == ERROR_ALREADY_EXISTS;

    if (uninstall) {
        setStartup(false);
        if (HWND other = FindWindowW(mainClass.c_str(), nullptr)) {
            COPYDATASTRUCT d{CMD_QUIT, 0, nullptr};
            DWORD_PTR res;
            SendMessageTimeoutW(other, WM_COPYDATA, 0, (LPARAM)&d, SMTO_ABORTIFHUNG, 5000, &res);
        }
        return 0;
    }
    if (running) {
        if (resident) return 0;
        HWND other = nullptr;
        for (int i = 0; i < 50 && !(other = FindWindowW(mainClass.c_str(), nullptr)); i++)
            Sleep(100);
        if (other) {
            DWORD pid = 0;
            GetWindowThreadProcessId(other, &pid);
            AllowSetForegroundWindow(pid);
            COPYDATASTRUCT d{cmd, 0, nullptr};
            SendMessageW(other, WM_COPYDATA, 0, (LPARAM)&d);
        }
        return 0;
    }

    CoInitialize(nullptr);
    Gdiplus::GdiplusStartupInput gs;
    ULONG_PTR token;
    Gdiplus::GdiplusStartup(&token, &gs, nullptr);
    CreateDirectoryW(dataDir.c_str(), nullptr);
    load();
    readLook();

    registerClass(mainClass.c_str(), mainProc);
    registerClass(L"SwiftSnipSettings", settingsProc);
    registerClass(L"SwiftSnipOverlay", overlayProc);
    registerClass(L"SwiftSnipOutline", outlineProc);
    hMain = CreateWindowExW(0, mainClass.c_str(), L"SwiftSnip", WS_POPUP, 0, 0, 0, 0, nullptr,
                            nullptr, inst, nullptr);
    HDC dc = GetDC(nullptr);
    dpi = GetDeviceCaps(dc, LOGPIXELSX);
    ReleaseDC(nullptr, dc);
    makeResources();
    registerKeys();
    updateTray(background);
    if (!resident) command(cmd);
    else quitIfIdle();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (hSettings && IsDialogMessageW(hSettings, &msg)) continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    for (HANDLE t : savers) {   // let unfinished pictures reach the disk
        WaitForSingleObject(t, 10000);
        CloseHandle(t);
    }
    Gdiplus::GdiplusShutdown(token);
    CoUninitialize();
    if (mutex) CloseHandle(mutex);
    return 0;
}
