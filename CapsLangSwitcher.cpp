#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <wtsapi32.h>
#include <objidl.h>
#include <gdiplus.h>
#include <taskschd.h>
#include <comdef.h>
#include <wrl/client.h>
#include <sddl.h>
#include <atomic>
#include <algorithm>
#include <memory>
#include <string>
#include <vector>

namespace {
using Microsoft::WRL::ComPtr;
constexpr wchar_t App[] = L"CapsLangSwitcher";
constexpr wchar_t Settings[] = L"Software\\CapsLangSwitcher";
constexpr wchar_t RunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr UINT TrayMessage = WM_APP + 1, SwitchMessage = WM_APP + 2;
constexpr UINT ChordMessage = WM_APP + 3, RenewMessage = WM_APP + 4;
constexpr UINT HookStatus = WM_APP + 5;
constexpr UINT FirstRunGuide = WM_APP + 6;
constexpr UINT_PTR RetryTimer = 1, HideTimer = 2, HookTimer = 3;
constexpr ULONG_PTR InputTag = 0x434C5357;
constexpr int Enabled = 100, Startup = 101, ShowOverlay = 102, MenuLanguage = 103;
constexpr int LanguageSettings = 104, Exit = 105, Repair = 106, ThemeBase = 200, PositionBase = 300;
const wchar_t* const themes[] = {L"Classic", L"Neon", L"Sakura", L"Aurora", L"Carbon",
    L"Sunset", L"MochiCat", L"BearCafe", L"BunnyGarden"};
const wchar_t* const positions[] = {L"Default", L"TopLeft", L"TopRight", L"BottomLeft", L"BottomCenter", L"BottomRight"};

HINSTANCE module;
HWND mainWindow, overlay;
HANDLE hookThread;
DWORD hookThreadId;
HHOOK hook;
NOTIFYICONDATAW tray{};
std::atomic<bool> enabled{true};
bool registeredHook = false, showOverlay = true, thaiMenu = true, elevated = false;
bool capsHeld = false, chord = false, spaceConsumed = false;
ULONGLONG lastGestureEvent;
int theme = 0, position = 0;
std::wstring label = L"EN", executable;
std::unique_ptr<Gdiplus::Bitmap> artwork;
ULONG_PTR graphicsToken;
UINT taskbarCreated;
struct Request { HWND window{}, focus{}; DWORD thread{}, process{}; HKL target{}; int attempts{}; };
Request pending, terminalRequest;

const wchar_t* Local(const wchar_t* th, const wchar_t* en) { return thaiMenu ? th : en; }

std::wstring ReadString(const wchar_t* key, const wchar_t* name) {
    wchar_t data[32768]{};
    DWORD size = sizeof data;
    return RegGetValueW(HKEY_CURRENT_USER, key, name, RRF_RT_REG_SZ, nullptr, data, &size)
        == ERROR_SUCCESS ? data : L"";
}

void Save(const wchar_t* name, const wchar_t* value) {
    RegSetKeyValueW(HKEY_CURRENT_USER, Settings, name, REG_SZ, value,
        static_cast<DWORD>((wcslen(value) + 1) * sizeof(wchar_t)));
}

template <size_t N>
int Index(const wchar_t* const (&choices)[N], const std::wstring& value) {
    for (size_t i = 0; i < N; ++i) if (value == choices[i]) return static_cast<int>(i);
    return 0;
}

void LoadSettings() {
    DWORD visible = 1, size = sizeof visible;
    RegGetValueW(HKEY_CURRENT_USER, Settings, L"ShowOsd", RRF_RT_REG_DWORD, nullptr, &visible, &size);
    showOverlay = visible != 0;
    thaiMenu = ReadString(Settings, L"MenuLanguage") != L"en";
    theme = Index(themes, ReadString(Settings, L"OverlayTheme"));
    position = Index(positions, ReadString(Settings, L"OsdPosition"));
}

void ShowFirstRunGuide(HWND owner) {
    DWORD seen = 0, size = sizeof seen;
    if (RegGetValueW(HKEY_CURRENT_USER, Settings, L"FirstRunGuideSeen", RRF_RT_REG_DWORD,
            nullptr, &seen, &size) == ERROR_SUCCESS && seen) return;

    const wchar_t* instructions = Local(
        L"กดแล้วปล่อย Caps Lock เพื่อสลับภาษาคีย์บอร์ด\n\n"
        L"กด Caps Lock ค้าง แล้วแตะ Spacebar เพื่อเปิดหรือปิด Caps Lock จริง\n"
        L"ป้าย Caps Lock จะค้างระหว่างที่เปิดอยู่\n\n"
        L"คลิกขวาที่ไอคอน EN / TH ตรงมุมขวาล่างของ Windows เพื่อเลือกธีมหรือตั้งค่า",
        L"Press and release Caps Lock to switch keyboard languages.\n\n"
        L"Hold Caps Lock and tap Spacebar to turn Caps Lock on or off.\n"
        L"The Caps Lock indicator stays visible while it is on.\n\n"
        L"Right-click the EN / TH icon in the Windows notification area for themes and settings.");
    if (MessageBoxW(owner, instructions, Local(L"เริ่มใช้ CapsLangSwitcher", L"Getting started with CapsLangSwitcher"),
            MB_OK | MB_SETFOREGROUND) == IDOK) {
        seen = 1;
        RegSetKeyValueW(HKEY_CURRENT_USER, Settings, L"FirstRunGuideSeen", REG_DWORD, &seen, sizeof seen);
    }
}

bool IsElevated() {
    HANDLE token;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION state{};
    DWORD size;
    bool result = GetTokenInformation(token, TokenElevation, &state, sizeof state, &size) && state.TokenIsElevated;
    CloseHandle(token);
    return result;
}

std::wstring UserSid() {
    HANDLE token;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return {};
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<BYTE> buffer(size);
    std::wstring sid;
    if (size && GetTokenInformation(token, TokenUser, buffer.data(), size, &size)) {
        wchar_t* value = nullptr;
        if (ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buffer.data())->User.Sid, &value)) {
            sid = value;
            LocalFree(value);
        }
    }
    CloseHandle(token);
    return sid;
}

std::wstring Xml(const std::wstring& text) {
    std::wstring result;
    for (wchar_t c : text) {
        if (c == L'&') result += L"&amp;";
        else if (c == L'<') result += L"&lt;";
        else if (c == L'>') result += L"&gt;";
        else result += c;
    }
    return result;
}

ComPtr<ITaskFolder> TaskFolder() {
    ComPtr<ITaskService> service;
    ComPtr<ITaskFolder> root;
    const _variant_t empty;
    if (SUCCEEDED(CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER,
            IID_PPV_ARGS(&service))) && SUCCEEDED(service->Connect(empty, empty, empty, empty))) {
        service->GetFolder(_bstr_t(L"\\"), &root);
    }
    return root;
}

bool StartupEnabled() {
    auto root = TaskFolder();
    ComPtr<IRegisteredTask> task;
    VARIANT_BOOL active = VARIANT_FALSE;
    if (root && SUCCEEDED(root->GetTask(_bstr_t(App), &task))) task->get_Enabled(&active);
    return active == VARIANT_TRUE || ReadString(RunKey, App) == L"\"" + executable + L"\"";
}

bool SetStartup(bool active) {
    auto root = TaskFolder();
    if (!active) {
        if (root) root->DeleteTask(_bstr_t(App), 0);
        RegDeleteKeyValueW(HKEY_CURRENT_USER, RunKey, App);
        return !StartupEnabled();
    }
    if (!elevated || !root) return false;
    auto sid = UserSid();
    if (sid.empty()) return false;
    std::wstring xml =
        L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">"
        L"<Triggers><LogonTrigger><UserId>" + sid + L"</UserId><Delay>PT5S</Delay></LogonTrigger></Triggers>"
        L"<Principals><Principal id=\"Author\"><UserId>" + sid + L"</UserId>"
        L"<LogonType>InteractiveToken</LogonType><RunLevel>HighestAvailable</RunLevel></Principal></Principals>"
        L"<Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>"
        L"<DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>"
        L"<StopIfGoingOnBatteries>false</StopIfGoingOnBatteries><StartWhenAvailable>true</StartWhenAvailable>"
        L"<ExecutionTimeLimit>PT0S</ExecutionTimeLimit>"
        L"<RestartOnFailure><Interval>PT1M</Interval><Count>3</Count></RestartOnFailure></Settings>"
        L"<Actions Context=\"Author\"><Exec><Command>" + Xml(executable) +
        L"</Command><WorkingDirectory>" + Xml(executable.substr(0, executable.find_last_of(L'\\'))) +
        L"</WorkingDirectory></Exec></Actions></Task>";
    ComPtr<IRegisteredTask> task;
    const _variant_t empty;
    if (FAILED(root->RegisterTask(_bstr_t(App), _bstr_t(xml.c_str()), TASK_CREATE_OR_UPDATE,
            _variant_t(sid.c_str()), empty, TASK_LOGON_INTERACTIVE_TOKEN, empty, &task))) return false;
    RegDeleteKeyValueW(HKEY_CURRENT_USER, RunKey, App);
    return true;
}

void Notify(const wchar_t* message) {
    tray.uFlags = NIF_INFO;
    wcscpy_s(tray.szInfoTitle, App);
    wcscpy_s(tray.szInfo, message);
    tray.dwInfoFlags = NIIF_WARNING;
    Shell_NotifyIconW(NIM_MODIFY, &tray);
}

std::wstring LayoutLabel(HKL layout) {
    wchar_t code[16]{};
    if (GetLocaleInfoW(LOWORD(reinterpret_cast<ULONG_PTR>(layout)), LOCALE_SISO639LANGNAME, code, 16)) {
        CharUpperBuffW(code, static_cast<DWORD>(wcslen(code)));
        return code;
    }
    return L"?";
}

HICON languageIcon;
std::wstring iconLabel;

HICON MakeLanguageIcon(const std::wstring& code) {
    if (!graphicsToken) return nullptr;
    const int width = GetSystemMetrics(SM_CXSMICON);
    const int height = GetSystemMetrics(SM_CYSMICON);
    if (width < 8 || height < 8) return nullptr;

    using namespace Gdiplus;
    Bitmap bitmap(width, height, PixelFormat32bppARGB);
    Graphics canvas(&bitmap);
    canvas.Clear(Color(0, 0, 0, 0));
    canvas.SetSmoothingMode(SmoothingModeAntiAlias);
    canvas.SetTextRenderingHint(TextRenderingHintAntiAliasGridFit);

    const REAL scale = static_cast<REAL>(height) / 16.0f;
    const REAL left = 0.7f * scale;
    const REAL right = static_cast<REAL>(width) - left;
    const REAL top = 2.1f * scale;
    const REAL bottom = static_cast<REAL>(height) - top;
    const REAL corner = 5.0f * scale;
    GraphicsPath badge;
    badge.AddArc(left, top, corner, corner, 180.0f, 90.0f);
    badge.AddArc(right - corner, top, corner, corner, 270.0f, 90.0f);
    badge.AddArc(right - corner, bottom - corner, corner, corner, 0.0f, 90.0f);
    badge.AddArc(left, bottom - corner, corner, corner, 90.0f, 90.0f);
    badge.CloseFigure();

    const bool thai = code == L"TH";
    SolidBrush fill(thai ? Color(255, 53, 36, 53) : Color(255, 33, 44, 63));
    Pen outline(thai ? Color(210, 190, 123, 151) : Color(210, 126, 158, 202), scale);
    SolidBrush ink(thai ? Color(255, 255, 220, 232) : Color(255, 225, 239, 255));
    canvas.FillPath(&fill, &badge);
    canvas.DrawPath(&outline, &badge);

    Gdiplus::Font font(L"Segoe UI", 9.0f * scale, FontStyleBold, UnitPixel);
    StringFormat format(StringFormat::GenericTypographic());
    format.SetAlignment(StringAlignmentCenter);
    format.SetLineAlignment(StringAlignmentCenter);
    format.SetFormatFlags(format.GetFormatFlags() | StringFormatFlagsNoWrap);
    RectF text(0.0f, 0.0f, static_cast<REAL>(width), static_cast<REAL>(height));
    canvas.DrawString(code.c_str(), -1, &font, text, &format, &ink);
    canvas.Flush(FlushIntentionSync);

    HICON result = nullptr;
    return bitmap.GetHICON(&result) == Ok ? result : nullptr;
}

void UpdateTray(HKL layout = nullptr) {
    if (layout) label = LayoutLabel(layout);
    std::wstring code = label.substr(0, 2);
    if (iconLabel != code) {
        if (HICON replacement = MakeLanguageIcon(code)) {
            if (languageIcon) DestroyIcon(languageIcon);
            languageIcon = replacement;
            iconLabel = code;
        }
    }
    tray.uFlags = NIF_ICON | NIF_TIP;
    tray.hIcon = languageIcon ? languageIcon : LoadIconW(module, MAKEINTRESOURCEW(1));
    std::wstring tip = label + L" | " + (!enabled ? Local(L"ปิดใช้งาน", L"Disabled")
        : registeredHook ? App : Local(L"กำลังกู้การดักปุ่ม", L"Recovering keyboard hook"));
    if (elevated) tip += L" (Admin)";
    wcscpy_s(tray.szTip, tip.c_str());
    Shell_NotifyIconW(NIM_MODIFY, &tray);
}

std::unique_ptr<Gdiplus::Bitmap> LoadArtwork(int index) {
    if (!index || !graphicsToken) return {};
    HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(200 + index), RT_RCDATA);
    if (!resource) return {};
    DWORD length = SizeofResource(module, resource);
    void* bytes = LockResource(LoadResource(module, resource));
    if (!bytes || !length) return {};
    ComPtr<IStream> stream;
    if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) return {};
    if (FAILED(stream->Write(bytes, length, nullptr))) return {};
    LARGE_INTEGER zero{};
    stream->Seek(zero, STREAM_SEEK_SET, nullptr);
    Gdiplus::Bitmap source(stream.Get());
    if (source.GetLastStatus() == Gdiplus::Ok) {
        auto bitmap = std::make_unique<Gdiplus::Bitmap>(220, 96, PixelFormat32bppPARGB);
        Gdiplus::Graphics output(bitmap.get());
        output.SetInterpolationMode(Gdiplus::InterpolationModeHighQualityBicubic);
        if (output.DrawImage(&source, 0, 0, 220, 96) == Gdiplus::Ok) return bitmap;
    }
    return {};
}

HMENU activeTrayMenu, activeThemeMenu;
int previewTheme = -1;
std::unique_ptr<Gdiplus::Bitmap> previewArtwork;
std::wstring overlayText;
const wchar_t* overlayCaption = nullptr;
bool capsLockOn = false, transientOverlay = false;

void RestoreCapsOverlay();

void EndThemePreview() {
    if (previewTheme < 0) return;
    ShowWindow(overlay, SW_HIDE);
    previewTheme = -1;
    previewArtwork.reset();
    RestoreCapsOverlay();
}

void PreviewTheme(int index) {
    if (!overlay || index == previewTheme) return;
    RECT row{};
    if (!GetMenuItemRect(nullptr, activeThemeMenu, index, &row)) return;
    RECT menuBounds = row;
    for (HMENU menu : {activeTrayMenu, activeThemeMenu}) {
        for (int edge : {0, GetMenuItemCount(menu) - 1}) {
            RECT bounds{};
            if (edge >= 0 && GetMenuItemRect(nullptr, menu, edge, &bounds))
                UnionRect(&menuBounds, &menuBounds, &bounds);
        }
    }
    MONITORINFO monitor{sizeof monitor};
    if (!GetMonitorInfoW(MonitorFromRect(&row, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    const RECT& work = monitor.rcWork;
    constexpr LONG gap = 10, width = 220, height = 96;
    if (work.right - work.left < width || work.bottom - work.top < height) return;
    LONG x = menuBounds.left - width - gap;
    LONG y = std::clamp(row.top + (row.bottom - row.top - height) / 2, work.top, work.bottom - height);
    if (x < work.left) {
        x = menuBounds.right + gap;
        if (x + width > work.right) {
            x = std::clamp(row.left, work.left, work.right - width);
            y = menuBounds.top - height - gap;
            if (y < work.top) y = std::min(menuBounds.bottom + gap, work.bottom - height);
        }
    }
    previewArtwork = index == theme ? nullptr : LoadArtwork(index);
    previewTheme = index;
    overlayText = L"EN / ไทย";
    overlayCaption = nullptr;
    KillTimer(mainWindow, HideTimer);
    transientOverlay = false;
    SetWindowPos(overlay, HWND_TOPMOST, x, y, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(overlay, nullptr, FALSE);
}

void ShowOsd(HWND target, const std::wstring& text, const wchar_t* caption = nullptr, UINT duration = 500) {
    if (!showOverlay || !overlay || previewTheme >= 0) return;
    MONITORINFO monitor{sizeof monitor};
    if (!GetMonitorInfoW(MonitorFromWindow(target, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    const RECT& r = monitor.rcWork;
    int x = (r.left + r.right - 220) / 2, y = r.top + (r.bottom - r.top) / 5;
    if (position == 1 || position == 3) x = r.left + 32;
    if (position == 2 || position == 5) x = r.right - 252;
    if (position == 1 || position == 2) y = r.top + 32;
    if (position >= 3) y = r.bottom - 128;
    overlayText = text;
    overlayCaption = caption;
    SetWindowPos(overlay, HWND_TOPMOST, x, y, 220, 96, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(overlay, nullptr, FALSE);
    KillTimer(mainWindow, HideTimer);
    transientOverlay = duration != 0;
    if (transientOverlay) SetTimer(mainWindow, HideTimer, duration, nullptr);
}

HANDLE promptRegular, promptSemibold;

HFONT CreateUiFont(int pixelHeight, bool semibold) {
    const wchar_t* family = (semibold ? promptSemibold : promptRegular) ? L"Prompt" : L"Segoe UI";
    return CreateFontW(-pixelHeight, 0, 0, 0, semibold ? FW_SEMIBOLD : FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, family);
}

LRESULT CALLBACK OverlayProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    if (message != WM_PAINT) return DefWindowProcW(window, message, w, l);
    PAINTSTRUCT paint{};
    HDC dc = BeginPaint(window, &paint);
    RECT rect{0, 0, 220, 96};
    FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    int displayedTheme = previewTheme >= 0 ? previewTheme : theme;
    auto* displayedArtwork = displayedTheme == theme ? artwork.get() : previewArtwork.get();
    {
        if (displayedArtwork) {
            Gdiplus::Graphics graphics(dc);
            graphics.DrawImage(displayedArtwork, 0, 0, 220, 96);
        }
    }
    bool light = displayedArtwork && (displayedTheme == 2 || displayedTheme >= 5);
    HFONT font = CreateUiFont(overlayCaption ? 28 : 38, true);
    HGDIOBJ old = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, light ? RGB(24, 16, 28) : RGB(255, 255, 255));
    constexpr UINT textFormat = DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX;
    RECT textRect = rect;
    if (overlayCaption) {
        HFONT captionFont = CreateUiFont(13, false);
        SelectObject(dc, captionFont);
        RECT captionRect{0, 15, rect.right, 39};
        DrawTextW(dc, overlayCaption, -1, &captionRect, textFormat);
        SelectObject(dc, font);
        DeleteObject(captionFont);
        textRect.top = 37;
        textRect.bottom = 82;
    }
    DrawTextW(dc, overlayText.c_str(), -1, &textRect, textFormat);
    SelectObject(dc, old);
    DeleteObject(font);
    EndPaint(window, &paint);
    return 0;
}

LRESULT CALLBACK KeyboardProc(int code, WPARAM message, LPARAM data) {
    if (code != HC_ACTION) return CallNextHookEx(nullptr, code, message, data);
    const auto& key = *reinterpret_cast<KBDLLHOOKSTRUCT*>(data);
    if ((key.flags & LLKHF_INJECTED) || (key.vkCode != VK_CAPITAL && key.vkCode != VK_SPACE))
        return CallNextHookEx(nullptr, code, message, data);
    const bool up = (key.flags & LLKHF_UP) != 0;
    if (key.vkCode == VK_CAPITAL && (enabled || capsHeld)) {
        lastGestureEvent = GetTickCount64();
        if (!up) {
            if (!capsHeld) chord = false;
            capsHeld = true;
            return 1;
        }
        if (!capsHeld) return CallNextHookEx(nullptr, code, message, data);
        capsHeld = false;
        if (!chord && enabled) PostMessageW(mainWindow, SwitchMessage, 0, 0);
        return 1;
    }
    if (key.vkCode == VK_SPACE && (spaceConsumed || (!up && capsHeld && enabled))) {
        lastGestureEvent = GetTickCount64();
        if (up) spaceConsumed = false;
        else if (!spaceConsumed) {
            spaceConsumed = true;
            if (!chord) PostMessageW(mainWindow, ChordMessage, 0, 0);
            chord = true;
        }
        return 1;
    }
    return CallNextHookEx(nullptr, code, message, data);
}

void RenewHook(bool force) {
    // Swallowed key events do not reliably update asynchronous key state.
    // Bound the deferral so a missing release cannot block recovery forever.
    if (!force && (capsHeld || spaceConsumed) && GetTickCount64() - lastGestureEvent < 4000) return;
    HHOOK replacement = SetWindowsHookExW(WH_KEYBOARD_LL, KeyboardProc, module, 0);
    if (replacement) {
        if (hook) UnhookWindowsHookEx(hook);
        hook = replacement;
        if (force || GetTickCount64() - lastGestureEvent >= 4000)
            capsHeld = chord = spaceConsumed = false;
    }
    PostMessageW(mainWindow, HookStatus, replacement != nullptr, 0);
}

DWORD WINAPI HookLoop(void*) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
    MSG message{};
    PeekMessageW(&message, nullptr, 0, 0, PM_NOREMOVE);
    RenewHook(true);
    UINT_PTR watchdog = SetTimer(nullptr, HookTimer, 5000, nullptr);
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (message.message == WM_TIMER && message.wParam == watchdog) RenewHook(false);
        if (message.message == RenewMessage) RenewHook(true);
    }
    if (watchdog) KillTimer(nullptr, watchdog);
    if (hook) UnhookWindowsHookEx(hook);
    return 0;
}

bool SendKeys(bool game) {
    INPUT keys[4]{};
    WORD codes[] = {static_cast<WORD>(game ? VK_LWIN : VK_CAPITAL),
        static_cast<WORD>(game ? VK_SPACE : VK_CAPITAL), VK_SPACE, VK_LWIN};
    UINT count = game ? 4 : 2;
    for (UINT i = 0; i < count; ++i) {
        keys[i].type = INPUT_KEYBOARD;
        keys[i].ki.wVk = codes[i];
        keys[i].ki.dwExtraInfo = InputTag;
        if (i >= count / 2) keys[i].ki.dwFlags = KEYEVENTF_KEYUP;
        if (codes[i] == VK_LWIN) keys[i].ki.dwFlags |= KEYEVENTF_EXTENDEDKEY;
    }
    if (SendInput(count, keys, sizeof(INPUT)) == count) return true;
    Notify(Local(L"Windows ไม่รับคำสั่งคีย์ลัด", L"Windows did not accept the keyboard shortcut"));
    return false;
}

bool SameLanguage(HKL a, HKL b) {
    return LOWORD(reinterpret_cast<ULONG_PTR>(a)) == LOWORD(reinterpret_cast<ULONG_PTR>(b));
}

std::wstring ProcessName(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    wchar_t path[MAX_PATH]{};
    DWORD size = ARRAYSIZE(path);
    bool success = QueryFullProcessImageNameW(process, 0, path, &size) != FALSE;
    CloseHandle(process);
    if (!success) return {};
    wchar_t* base = wcsrchr(path, L'\\');
    CharLowerBuffW(path, size);
    return base ? base + 1 : path;
}

bool GameWindow(HWND window, const std::wstring& name) {
    if (name == L"fczf.exe" || name.find(L"fifaonline") != std::wstring::npos ||
        name.find(L"fconline") != std::wstring::npos || name.find(L"fifa4") != std::wstring::npos) return true;
    RECT rect{};
    MONITORINFO monitor{sizeof monitor};
    if (!GetWindowRect(window, &rect) ||
        !GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) return false;
    const RECT& r = monitor.rcMonitor;
    return abs(rect.left - r.left) <= 2 && abs(rect.right - r.right) <= 2 &&
        abs(rect.top - r.top) <= 2 && abs(rect.bottom - r.bottom) <= 2;
}

HWND CapsOverlayTarget() {
    if (!enabled || !showOverlay) return nullptr;
    HWND target = GetForegroundWindow();
    DWORD pid = 0;
    if (target) GetWindowThreadProcessId(target, &pid);
    return target && !GameWindow(target, ProcessName(pid)) ? target : nullptr;
}

void RestoreCapsOverlay() {
    if (previewTheme >= 0 || transientOverlay) return;
    HWND target = capsLockOn ? CapsOverlayTarget() : nullptr;
    if (target) ShowOsd(target, Local(L"เปิด", L"On"), L"Caps Lock", 0);
    else if (overlay) ShowWindow(overlay, SW_HIDE);
}

void CALLBACK ForegroundChanged(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) {
    if (!capsLockOn || !showOverlay || !enabled || previewTheme >= 0) return;
    if (!CapsOverlayTarget()) {
        KillTimer(mainWindow, HideTimer);
        transientOverlay = false;
        ShowWindow(overlay, SW_HIDE);
    } else {
        RestoreCapsOverlay();
    }
}

void ToggleCapsLock() {
    // SendInput queues the toggle, so read the previous state before sending it.
    bool turningOn = (GetKeyState(VK_CAPITAL) & 1) == 0;
    if (!SendKeys(false)) return;
    capsLockOn = turningOn;
    HWND target = CapsOverlayTarget();
    if (!target) return;
    ShowOsd(target, turningOn ? Local(L"เปิด", L"On") : Local(L"ปิด", L"Off"),
        L"Caps Lock", turningOn ? 0 : 900);
}

bool PostLayout(const Request& request) {
    bool sent = PostMessageW(request.window, WM_INPUTLANGCHANGEREQUEST, 0,
        reinterpret_cast<LPARAM>(request.target)) != FALSE;
    if (request.focus && request.focus != request.window) {
        sent = PostMessageW(request.focus, WM_INPUTLANGCHANGEREQUEST, 0,
            reinterpret_cast<LPARAM>(request.target)) || sent;
    }
    return sent;
}

void RetryLayout() {
    DWORD process = 0;
    if (!pending.window || GetForegroundWindow() != pending.window ||
        GetWindowThreadProcessId(pending.window, &process) != pending.thread || process != pending.process ||
        GetKeyboardLayout(pending.thread) == pending.target || pending.attempts >= 3 || !enabled) {
        KillTimer(mainWindow, RetryTimer);
        pending = {};
        return;
    }
    GUITHREADINFO info{sizeof info};
    pending.focus = GetGUIThreadInfo(pending.thread, &info) ? info.hwndFocus : nullptr;
    PostLayout(pending);
    ++pending.attempts;
}

std::vector<HKL> AvailableLayouts() {
    int count = GetKeyboardLayoutList(0, nullptr);
    std::vector<HKL> layouts(count);
    if (count) layouts.resize(GetKeyboardLayoutList(count, layouts.data()));
    if (layouts.size() >= 2) return layouts;
    for (unsigned index = 1; index <= 32; ++index) {
        auto id = ReadString(L"Keyboard Layout\\Preload", std::to_wstring(index).c_str());
        if (id.empty()) break;
        HKL layout = LoadKeyboardLayoutW(id.c_str(), KLF_SUBSTITUTE_OK);
        if (layout && std::find(layouts.begin(), layouts.end(), layout) == layouts.end())
            layouts.push_back(layout);
    }
    return layouts;
}

void SwitchLanguage() {
    if (!enabled) return;
    Request request{};
    request.window = GetForegroundWindow();
    if (!request.window) return;
    request.thread = GetWindowThreadProcessId(request.window, &request.process);
    if (!request.thread) return;
    const auto name = ProcessName(request.process);
    if (GameWindow(request.window, name)) {
        pending = {};
        KillTimer(mainWindow, RetryTimer);
        ShowWindow(overlay, SW_HIDE);
        SendKeys(true);
        return;
    }
    auto layouts = AvailableLayouts();
    if (layouts.size() < 2) return;
    HKL current = GetKeyboardLayout(request.thread);
    if (pending.window == request.window && pending.thread == request.thread &&
        pending.process == request.process && pending.target) current = pending.target;
    bool terminal = name == L"windowsterminal.exe" || name == L"conhost.exe" || name == L"openconsole.exe";
    if (terminal && terminalRequest.window == request.window && terminalRequest.thread == request.thread &&
        terminalRequest.process == request.process) current = terminalRequest.target;
    auto at = std::find(layouts.begin(), layouts.end(), current);
    if (at == layouts.end())
        at = std::find_if(layouts.begin(), layouts.end(), [&](HKL layout) { return SameLanguage(layout, current); });
    request.target = at == layouts.end() || ++at == layouts.end() ? layouts.front() : *at;
    GUITHREADINFO info{sizeof info};
    if (GetGUIThreadInfo(request.thread, &info)) request.focus = info.hwndFocus;
    if (!PostLayout(request)) return;
    if (terminal) terminalRequest = request;
    pending = request;
    SetTimer(mainWindow, RetryTimer, 45, nullptr);
    UpdateTray(request.target);
    ShowOsd(request.window, label == L"TH" ? L"ไทย" : label);
}

void InstallTray() {
    tray.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    tray.uCallbackMessage = TrayMessage;
    tray.hIcon = languageIcon ? languageIcon : LoadIconW(module, MAKEINTRESOURCEW(1));
    if (!tray.hIcon) tray.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(tray.szTip, App);
    Shell_NotifyIconW(NIM_ADD, &tray);
    UpdateTray();
}

struct MenuColors {
    COLORREF background, ink, muted, accent, selection, off, knob, divider, quit;
};

constexpr MenuColors LightMenu{
    RGB(249, 250, 253), RGB(34, 43, 62), RGB(90, 106, 131), RGB(54, 83, 166),
    RGB(230, 237, 254), RGB(116, 130, 151), RGB(255, 255, 255), RGB(223, 229, 240), RGB(156, 47, 63)
};
constexpr MenuColors DarkMenu{
    RGB(31, 33, 40), RGB(237, 240, 249), RGB(172, 182, 204), RGB(155, 180, 255),
    RGB(51, 59, 78), RGB(95, 105, 127), RGB(24, 31, 49), RGB(62, 67, 81), RGB(255, 158, 173)
};

const MenuColors& WindowsMenuColors() {
    DWORD light = 1, size = sizeof light;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &light, &size) != ERROR_SUCCESS) {
        light = 1;
    }
    return light ? LightMenu : DarkMenu;
}

struct TrayMenuItem {
    const wchar_t* text;
    enum { Action, Toggle, Choice, Submenu, Heading, Divider, Quit } style;
    bool checked;
    const MenuColors& colors;
};

HANDLE LoadMenuFont(WORD id) {
    HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(id), RT_RCDATA);
    if (!resource) return nullptr;
    void* bytes = LockResource(LoadResource(module, resource));
    if (!bytes) return nullptr;
    DWORD installed = 0;
    return AddFontMemResourceEx(bytes, SizeofResource(module, resource), nullptr, &installed);
}

int MenuPx(int value) { return MulDiv(value, GetDpiForSystem(), 96); }

HFONT MenuFont(bool bold, int size) {
    return CreateUiFont(MenuPx(size), bold);
}

void MenuFill(HDC dc, const RECT& rect, COLORREF color) {
    SetDCBrushColor(dc, color);
    FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}

void MenuPill(HDC dc, const RECT& rect, int diameter, COLORREF color) {
    auto brush = SelectObject(dc, GetStockObject(DC_BRUSH));
    auto pen = SelectObject(dc, GetStockObject(NULL_PEN));
    SetDCBrushColor(dc, color);
    RoundRect(dc, rect.left, rect.top, rect.right, rect.bottom, diameter, diameter);
    SelectObject(dc, pen);
    SelectObject(dc, brush);
}

bool MeasureTrayMenu(MEASUREITEMSTRUCT* measure) {
    if (measure->CtlType != ODT_MENU || !measure->itemData) return false;
    const auto& item = *reinterpret_cast<const TrayMenuItem*>(measure->itemData);
    measure->itemHeight = MenuPx(item.style == TrayMenuItem::Divider ? 9 : item.style == TrayMenuItem::Heading ? 27 : 31);
    measure->itemWidth = MenuPx(item.style == TrayMenuItem::Heading ? 235 : 185);
    HDC dc = GetDC(nullptr);
    if (dc) {
        bool heading = item.style == TrayMenuItem::Heading;
        auto font = MenuFont(heading || item.checked, heading ? 12 : 14);
        auto previous = SelectObject(dc, font);
        SIZE text{};
        GetTextExtentPoint32W(dc, item.text, static_cast<int>(wcslen(item.text)), &text);
        measure->itemWidth = std::max(measure->itemWidth, static_cast<UINT>(text.cx + MenuPx(66)));
        SelectObject(dc, previous);
        DeleteObject(font);
        ReleaseDC(nullptr, dc);
    }
    return true;
}

bool DrawTrayMenu(const DRAWITEMSTRUCT* draw) {
    if (draw->CtlType != ODT_MENU || !draw->itemData) return false;
    const auto& item = *reinterpret_cast<const TrayMenuItem*>(draw->itemData);
    const auto& colors = item.colors;
    HDC dc = draw->hDC;
    RECT rect = draw->rcItem;
    int saved = SaveDC(dc);
    MenuFill(dc, rect, colors.background);
    int mid = (rect.top + rect.bottom) / 2;
    if (item.style == TrayMenuItem::Divider) {
        MenuFill(dc, RECT{rect.left + MenuPx(12), mid, rect.right - MenuPx(12), mid + 1}, colors.divider);
    } else {
        if ((draw->itemState & ODS_SELECTED) && item.style != TrayMenuItem::Heading) {
            RECT selection = rect;
            InflateRect(&selection, -MenuPx(5), -MenuPx(1));
            MenuPill(dc, selection, MenuPx(10), colors.selection);
        }
        if (item.style == TrayMenuItem::Toggle) {
            int x = rect.right - MenuPx(27);
            MenuPill(dc, RECT{x, mid - MenuPx(6), x + MenuPx(23), mid + MenuPx(6)}, MenuPx(12),
                item.checked ? colors.accent : colors.off);
            x += MenuPx(item.checked ? 13 : 2);
            MenuPill(dc, RECT{x, mid - MenuPx(4), x + MenuPx(8), mid + MenuPx(4)}, MenuPx(8), colors.knob);
        } else if (item.style == TrayMenuItem::Choice && item.checked) {
            int x = rect.left + MenuPx(12);
            MenuPill(dc, RECT{x, mid - MenuPx(3), x + MenuPx(6), mid + MenuPx(3)}, MenuPx(6), colors.accent);
        } else if (item.style == TrayMenuItem::Submenu) {
            int x = rect.right - MenuPx(21);
            auto pen = CreatePen(PS_SOLID, MenuPx(1), colors.muted);
            auto oldPen = SelectObject(dc, pen);
            MoveToEx(dc, x, mid - MenuPx(4), nullptr);
            LineTo(dc, x + MenuPx(4), mid);
            LineTo(dc, x, mid + MenuPx(4));
            SelectObject(dc, oldPen);
            DeleteObject(pen);
        }
        bool heading = item.style == TrayMenuItem::Heading;
        HFONT font = MenuFont(heading || item.checked, heading ? 12 : 14);
        SelectObject(dc, font);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, heading ? colors.muted : item.style == TrayMenuItem::Quit ? colors.quit : colors.ink);
        rect.left += MenuPx(item.style == TrayMenuItem::Choice ? 26 : 14);
        rect.right -= MenuPx(31);
        DrawTextW(dc, item.text, -1, &rect, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
        RestoreDC(dc, saved);
        DeleteObject(font);
        return true;
    }
    RestoreDC(dc, saved);
    return true;
}

void Menu() {
    HMENU menu = CreatePopupMenu(), themeMenu = CreatePopupMenu(), positionMenu = CreatePopupMenu();
    if (!menu || !themeMenu || !positionMenu) {
        if (menu) DestroyMenu(menu);
        if (themeMenu) DestroyMenu(themeMenu);
        if (positionMenu) DestroyMenu(positionMenu);
        return;
    }
    HIGHCONTRASTW accessibility{sizeof accessibility};
    bool custom = !SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof accessibility, &accessibility, 0) ||
        !(accessibility.dwFlags & HCF_HIGHCONTRASTON);
    const auto& colors = WindowsMenuColors();
    HBRUSH background = custom ? CreateSolidBrush(colors.background) : nullptr;
    if (background) {
        MENUINFO info{sizeof info};
        info.fMask = MIM_BACKGROUND;
        info.hbrBack = background;
        for (HMENU surface : {menu, themeMenu, positionMenu}) SetMenuInfo(surface, &info);
    }
    std::vector<std::unique_ptr<TrayMenuItem>> items;
    auto add = [&](HMENU target, UINT id, const wchar_t* text, decltype(TrayMenuItem::style) style,
                   bool checked = false, HMENU submenu = nullptr) {
        if (!custom) {
            if (style == TrayMenuItem::Heading) return;
            UINT flags = style == TrayMenuItem::Divider ? MF_SEPARATOR : MF_STRING;
            if (checked) flags |= MF_CHECKED;
            if (submenu) flags |= MF_POPUP;
            AppendMenuW(target, flags, submenu ? reinterpret_cast<UINT_PTR>(submenu) : id, text);
            return;
        }
        items.push_back(std::make_unique<TrayMenuItem>(TrayMenuItem{text, style, checked, colors}));
        MENUITEMINFOW info{sizeof info};
        info.fMask = MIIM_FTYPE | MIIM_STRING | MIIM_DATA | MIIM_ID | MIIM_STATE;
        info.fType = MFT_OWNERDRAW;
        info.wID = id;
        if (checked) info.fState |= MFS_CHECKED;
        if (style == TrayMenuItem::Heading || style == TrayMenuItem::Divider) info.fState |= MFS_DISABLED;
        info.dwTypeData = const_cast<wchar_t*>(text);
        info.dwItemData = reinterpret_cast<ULONG_PTR>(items.back().get());
        if (submenu) { info.fMask |= MIIM_SUBMENU; info.hSubMenu = submenu; }
        InsertMenuItemW(target, GetMenuItemCount(target), TRUE, &info);
    };
    using Item = TrayMenuItem;
    add(menu, 0, L"CapsLangSwitcher", Item::Heading);
    add(menu, Enabled, Local(L"สลับภาษาด้วย Caps Lock", L"Switch with Caps Lock"), Item::Toggle, enabled);
    add(menu, Startup, Local(L"เปิดพร้อม Windows", L"Start with Windows"), Item::Toggle, StartupEnabled());
    add(menu, 0, L"", Item::Divider);
    add(menu, ShowOverlay, Local(L"แสดงป้ายภาษา", L"Show language overlay"), Item::Toggle, showOverlay);
    for (int i = 0; i < ARRAYSIZE(themes); ++i)
        add(themeMenu, ThemeBase + i, themes[i], Item::Choice, i == theme);
    const wchar_t* thaiPositions[] = {L"ค่าเริ่มต้น", L"ซ้ายบน", L"ขวาบน", L"ซ้ายล่าง", L"กลางล่าง", L"ขวาล่าง"};
    for (int i = 0; i < ARRAYSIZE(positions); ++i)
        add(positionMenu, PositionBase + i, Local(thaiPositions[i], positions[i]), Item::Choice, i == position);
    add(menu, 0, Local(L"ธีมโอเวอร์เลย์", L"Overlay theme"), Item::Submenu, false, themeMenu);
    add(menu, 0, Local(L"ตำแหน่งป้ายภาษา", L"Overlay position"), Item::Submenu, false, positionMenu);
    add(menu, 0, L"", Item::Divider);
    add(menu, MenuLanguage, Local(L"เปลี่ยนเมนูเป็น English", L"Switch menu to ไทย"), Item::Action);
    add(menu, Repair, Local(L"ซ่อมการดักปุ่ม", L"Repair keyboard hook"), Item::Action);
    add(menu, LanguageSettings, Local(L"ตั้งค่าภาษา Windows", L"Windows language settings"), Item::Action);
    add(menu, 0, L"", Item::Divider);
    add(menu, Exit, Local(L"ออกจากโปรแกรม", L"Exit"), Item::Quit);
    POINT cursor{};
    GetCursorPos(&cursor);
    SetForegroundWindow(mainWindow);
    activeTrayMenu = menu;
    activeThemeMenu = themeMenu;
    UINT command = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD, cursor.x, cursor.y, 0, mainWindow, nullptr);
    EndThemePreview();
    activeTrayMenu = activeThemeMenu = nullptr;
    PostMessageW(mainWindow, WM_NULL, 0, 0);
    DestroyMenu(menu);
    if (background) DeleteObject(background);
    if (command == Enabled) {
        enabled = !enabled;
        UpdateTray();
        if (enabled) {
            capsLockOn = (GetKeyState(VK_CAPITAL) & 1) != 0;
            PostThreadMessageW(hookThreadId, RenewMessage, 0, 0);
        }
        RestoreCapsOverlay();
    } else if (command == Startup) {
        if (!SetStartup(!StartupEnabled()))
            Notify(Local(L"เปลี่ยนการตั้งค่าเปิดพร้อม Windows ไม่สำเร็จ", L"Could not update startup settings"));
    } else if (command == ShowOverlay) {
        showOverlay = !showOverlay;
        DWORD value = showOverlay;
        RegSetKeyValueW(HKEY_CURRENT_USER, Settings, L"ShowOsd", REG_DWORD, &value, sizeof value);
        if (!showOverlay) {
            KillTimer(mainWindow, HideTimer);
            transientOverlay = false;
        }
        RestoreCapsOverlay();
    } else if (command == MenuLanguage) {
        thaiMenu = !thaiMenu;
        Save(L"MenuLanguage", thaiMenu ? L"th" : L"en");
        UpdateTray();
        RestoreCapsOverlay();
    } else if (command == Repair) {
        PostThreadMessageW(hookThreadId, RenewMessage, 0, 0);
    } else if (command == LanguageSettings) {
        ShellExecuteW(nullptr, L"open", L"ms-settings:typing", nullptr, nullptr, SW_SHOWNORMAL);
    } else if (command == Exit) {
        DestroyWindow(mainWindow);
    } else if (command >= ThemeBase && command < ThemeBase + ARRAYSIZE(themes)) {
        theme = command - ThemeBase;
        Save(L"OverlayTheme", themes[theme]);
        artwork = LoadArtwork(theme);
        ShowOsd(WindowFromPoint(cursor), L"EN / ไทย");
    } else if (command >= PositionBase && command < PositionBase + ARRAYSIZE(positions)) {
        position = command - PositionBase;
        Save(L"OsdPosition", positions[position]);
        RestoreCapsOverlay();
    }
}

LRESULT CALLBACK MainProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == taskbarCreated) { InstallTray(); return 0; }
    switch (message) {
    case FirstRunGuide: ShowFirstRunGuide(window); return 0;
    case WM_MENUSELECT: {
        UINT id = LOWORD(w);
        if (activeThemeMenu && reinterpret_cast<HMENU>(l) == activeThemeMenu &&
            !(HIWORD(w) & MF_POPUP) && id >= ThemeBase && id < ThemeBase + ARRAYSIZE(themes)) {
            PreviewTheme(static_cast<int>(id) - ThemeBase);
        } else {
            EndThemePreview();
        }
        return 0;
    }
    case WM_MEASUREITEM:
        if (MeasureTrayMenu(reinterpret_cast<MEASUREITEMSTRUCT*>(l))) return TRUE;
        return DefWindowProcW(window, message, w, l);
    case WM_DRAWITEM:
        if (DrawTrayMenu(reinterpret_cast<const DRAWITEMSTRUCT*>(l))) return TRUE;
        return DefWindowProcW(window, message, w, l);
    case TrayMessage:
        if (l == WM_RBUTTONUP || l == WM_CONTEXTMENU) Menu();
        return 0;
    case SwitchMessage: SwitchLanguage(); return 0;
    case ChordMessage: if (enabled) ToggleCapsLock(); return 0;
    case HookStatus: registeredHook = w != 0; UpdateTray(); return 0;
    case WM_TIMER:
        if (w == RetryTimer) RetryLayout();
        if (w == HideTimer && transientOverlay) {
            KillTimer(window, HideTimer);
            transientOverlay = false;
            RestoreCapsOverlay();
        }
        return 0;
    case WM_POWERBROADCAST:
        if (w == PBT_APMRESUMEAUTOMATIC) PostThreadMessageW(hookThreadId, RenewMessage, 0, 0);
        return TRUE;
    case WM_WTSSESSION_CHANGE:
        if (w == WTS_SESSION_UNLOCK || w == WTS_CONSOLE_CONNECT || w == WTS_REMOTE_CONNECT)
            PostThreadMessageW(hookThreadId, RenewMessage, 0, 0);
        return 0;
    case WM_DESTROY:
        WTSUnRegisterSessionNotification(window);
        PostQuitMessage(0);
        return 0;
    default: return DefWindowProcW(window, message, w, l);
    }
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR arguments, int) {
    module = instance;
    elevated = IsElevated();
    wchar_t path[MAX_PATH]{};
    DWORD length = GetModuleFileNameW(nullptr, path, ARRAYSIZE(path));
    if (!length || length == ARRAYSIZE(path)) return 1;
    executable = path;
    HANDLE singleton = CreateMutexW(nullptr, TRUE, L"Global\\CapsLangSwitcher");
    if (!singleton) return GetLastError() == ERROR_ACCESS_DENIED ? 0 : 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        DWORD wait = elevated && wcscmp(arguments, L"--elevated") == 0
            ? WaitForSingleObject(singleton, 2000) : WAIT_TIMEOUT;
        if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) { CloseHandle(singleton); return 0; }
    }
    if (!elevated) {
        // Launch first, then release the mutex. The elevated child retries briefly
        // if it reaches this point before the unelevated parent exits.
        SHELLEXECUTEINFOW launch{sizeof launch};
        launch.lpVerb = L"runas";
        launch.lpFile = executable.c_str();
        launch.lpParameters = L"--elevated";
        launch.nShow = SW_SHOWNORMAL;
        if (ShellExecuteExW(&launch)) { ReleaseMutex(singleton); CloseHandle(singleton); return 0; }
    }
    SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
    HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    LoadSettings();
    WNDCLASSW mainClass{};
    mainClass.hInstance = module;
    mainClass.lpfnWndProc = MainProc;
    mainClass.lpszClassName = App;
    WNDCLASSW overlayClass = mainClass;
    overlayClass.lpfnWndProc = OverlayProc;
    overlayClass.lpszClassName = L"CapsLangSwitcherOverlay";
    RegisterClassW(&mainClass);
    RegisterClassW(&overlayClass);
    taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    mainWindow = CreateWindowExW(WS_EX_TOOLWINDOW, App, App, WS_OVERLAPPED, 0, 0, 0, 0,
        nullptr, nullptr, module, nullptr);
    if (!mainWindow) { CloseHandle(singleton); if (SUCCEEDED(com)) CoUninitialize(); return 1; }
    promptRegular = LoadMenuFont(301);
    promptSemibold = LoadMenuFont(302);
    overlay = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
        overlayClass.lpszClassName, L"", WS_POPUP, 0, 0, 220, 96, nullptr, nullptr, module, nullptr);
    if (overlay) {
        HRGN region = CreateRoundRectRgn(0, 0, 220, 96, 20, 20);
        if (!SetWindowRgn(overlay, region, FALSE)) DeleteObject(region);
        SetLayeredWindowAttributes(overlay, 0, 235, LWA_ALPHA);
    }
    Gdiplus::GdiplusStartupInput graphics;
    Gdiplus::GdiplusStartup(&graphicsToken, &graphics, nullptr);
    artwork = LoadArtwork(theme);
    tray.cbSize = sizeof tray;
    tray.hWnd = mainWindow;
    tray.uID = 1;
    InstallTray();
    HWND foreground = GetForegroundWindow();
    if (foreground) UpdateTray(GetKeyboardLayout(GetWindowThreadProcessId(foreground, nullptr)));
    WTSRegisterSessionNotification(mainWindow, NOTIFY_FOR_THIS_SESSION);
    hookThread = CreateThread(nullptr, 0, HookLoop, nullptr, 0, &hookThreadId);
    HWINEVENTHOOK foregroundHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND,
        nullptr, ForegroundChanged, 0, 0, WINEVENT_OUTOFCONTEXT);
    capsLockOn = (GetKeyState(VK_CAPITAL) & 1) != 0;
    RestoreCapsOverlay();
    if (!hookThread)
        Notify(Local(L"เริ่มตัวดัก Caps Lock ไม่สำเร็จ", L"Could not start the keyboard hook"));
    PostMessageW(mainWindow, FirstRunGuide, 0, 0);
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (hookThread) {
        if (PostThreadMessageW(hookThreadId, WM_QUIT, 0, 0)) WaitForSingleObject(hookThread, 1000);
        CloseHandle(hookThread);
    }
    Shell_NotifyIconW(NIM_DELETE, &tray);
    if (foregroundHook) UnhookWinEvent(foregroundHook);
    if (languageIcon) DestroyIcon(languageIcon);
    if (overlay) DestroyWindow(overlay);
    artwork.reset();
    if (graphicsToken) Gdiplus::GdiplusShutdown(graphicsToken);
    if (promptRegular) RemoveFontMemResourceEx(promptRegular);
    if (promptSemibold) RemoveFontMemResourceEx(promptSemibold);
    if (SUCCEEDED(com)) CoUninitialize();
    CloseHandle(singleton);
    return 0;
}
