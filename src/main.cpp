// moonphase – Windows 11 system-tray application
// Shows a rendered moon-phase icon; hovering reveals the phase name and
// the number of days until the next main phase.
//
// Left-double-click: moon-phase chart window
// Right-click:       context menu  (Exit)

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define UNICODE
#define _UNICODE

#include <windows.h>
#include <shellapi.h>
#include <strsafe.h>
#include <ctime>
#include <cstdio>

#include "moon.h"
#include "icon.h"

#define IDI_APPICON 1

// ============================================================================
// Mushroom farming data (indexed by MoonPhase::phaseIndex 0–7)
// Source: in-game moon-phase farming chart
// ============================================================================
struct MushroomData
{
    const wchar_t* robustly; // grows well this phase
    const wchar_t* poorly;   // grows poorly this phase
};

static const MushroomData MUSHROOM_DATA[8] = {
    // 0: New Moon
    { L"Boletus, Charged, Goblin, Blusher, Granamurch, Black Foot, Ghost",
      L"Field, Coral, Groxmax, Pixie's" },
    // 1: Waxing Crescent
    { L"Mycena, Iocaline, Fly Amanita, Blood, Wizard's",
      L"Boletus, Blusher, Blastcap, Porcini, Granamurch" },
    // 2: First Quarter
    { L"Mycena, Coral, Iocaline, Pixie's, Wizard's",
      L"Field, Blood, Groxmax, False Agaric" },
    // 3: Waxing Gibbous
    { L"Field, Coral, Groxmax, Pixie's, Charged",
      L"Parasol, Milk Cap, Blastcap, Porcini, Fly Amanita" },
    // 4: Full Moon
    { L"Parasol, Fly Amanita, Milk Cap, Granamurch, Blastcap, Ghost, Porcini",
      L"Boletus, Goblin, Mycena, Iocaline, Blood, Black Foot, Charged, Wizard's" },
    // 5: Waning Gibbous
    { L"Boletus, Blusher, Blastcap, Porcini",
      L"Mycena, Goblin, Iocaline, Blood, Fly Amanita, Wizard's, Ghost" },
    // 6: Last Quarter
    { L"Field, Blood, Groxmax, False Agaric",
      L"Mycena, Coral, Iocaline, Pixie's, Wizard's" },
    // 7: Waning Crescent
    { L"Parasol, Milk Cap, False Agaric, Black Foot",
      L"Coral, Groxmax, Pixie's, Charged, Ghost" },
};

// ============================================================================
// Per-mushroom details – level requirement and best growing substrate.
// ============================================================================
struct MushroomDetails
{
    const wchar_t* key;
    int            level;
    const wchar_t* veryWellIn;
};

static const MushroomDetails MUSHROOM_DETAILS[] = {
    { L"Mycena", 5, L"Limbs" },
    { L"Boletus", 10, L"Exotic" },
    { L"Goblin", 12, L"Exotic" },
    { L"Field", 15, L"Organs" },
    { L"Blusher", 20, L"Exotic" },
    { L"Milk Cap", 25, L"Organs" },
    { L"Blood", 30, L"Limbs" },
    { L"Blastcap", 33, L"Organs" },
    { L"Iocaline", 40, L"Limbs" },
    { L"Coral", 40, L"Limbs" },
    { L"Groxmax", 47, L"Organs" },
    { L"Porcini", 55, L"Exotic" },
    { L"False Agaric", 57, L"Limbs" },
    { L"Black Foot", 64, L"Exotic" },
    { L"Pixie's", 70, L"Organs" },
    { L"Wizard's", 75, L"Organs" },
    { L"Fly Amanita", 77, L"Organs" },
    { L"Charged", 80, L"Exotic" },
    { L"Granamurch", 85, L"Limbs" },
    { L"Ghost", 90, L"Meat" },
    { L"Parasol", 0, L"Organs" },
};

static const MushroomDetails* FindMushroomDetails(const wchar_t* key)
{
    for (const auto& d : MUSHROOM_DETAILS)
    {
        if (wcscmp(d.key, key) == 0)
        {
            return &d;
        }
    }
    return nullptr;
}

// ============================================================================
// In-game time constants and state
// 1 real minute = 12 in-game minutes  (120 real min = 1 in-game day of 1440 min)
// ============================================================================
static constexpr double INGAME_MINS_PER_REAL_MIN = (24.0 * 60.0) / 120.0; // = 12.0

static time_t g_syncRealTime      = 0;
static int    g_syncInGameMinutes = 0;   // in-game minutes (0-1439) at sync instant
static bool   g_synced            = false;
static int    g_prevInGameMinutes = -1;  // used to detect day rollover

static constexpr int MAX_ALARMS = 20;
struct InGameAlarm
{
    int  targetMinutes; // 0-1439
    bool fired;
};
static InGameAlarm g_alarms[MAX_ALARMS] = {};
static int         g_alarmCount         = 0;

static const wchar_t GORGON_REG_KEY[] = L"Software\\GorgonHelper";

static int GetCurrentInGameMinutes()
{
    if (!g_synced) return -1;
    time_t now = time(nullptr);
    double realElapsedSecs = difftime(now, g_syncRealTime);
    double ingameElapsedMins = (realElapsedSecs / 60.0) * INGAME_MINS_PER_REAL_MIN;
    int totalMins = g_syncInGameMinutes + (int)ingameElapsedMins;
    return ((totalMins % (24 * 60)) + 24 * 60) % (24 * 60);
}

static void SaveSyncToRegistry()
{
    HKEY hk;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, GORGON_REG_KEY, 0, nullptr, 0,
                        KEY_WRITE, nullptr, &hk, nullptr) != ERROR_SUCCESS)
        return;
    ULONGLONG t = (ULONGLONG)g_syncRealTime;
    RegSetValueExW(hk, L"SyncRealTime", 0, REG_QWORD, (const BYTE*)&t, sizeof(t));
    DWORD m = (DWORD)g_syncInGameMinutes;
    RegSetValueExW(hk, L"SyncInGameMinutes", 0, REG_DWORD, (const BYTE*)&m, sizeof(m));
    RegCloseKey(hk);
}

static void SaveAlarmsToRegistry()
{
    HKEY hk;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, GORGON_REG_KEY, 0, nullptr, 0,
                        KEY_WRITE, nullptr, &hk, nullptr) != ERROR_SUCCESS)
        return;
    DWORD data[MAX_ALARMS];
    for (int i = 0; i < g_alarmCount; i++)
        data[i] = (DWORD)g_alarms[i].targetMinutes;
    RegSetValueExW(hk, L"Alarms", 0, REG_BINARY,
                   (const BYTE*)data, g_alarmCount * (DWORD)sizeof(DWORD));
    RegCloseKey(hk);
}

static void LoadRegistryState()
{
    HKEY hk;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, GORGON_REG_KEY, 0, KEY_READ, &hk) != ERROR_SUCCESS)
        return;

    // Sync point
    ULONGLONG t = 0;
    DWORD sz = sizeof(t), type = REG_QWORD;
    if (RegQueryValueExW(hk, L"SyncRealTime", nullptr, &type, (BYTE*)&t, &sz) == ERROR_SUCCESS)
    {
        g_syncRealTime = (time_t)t;
        DWORD m = 0; sz = sizeof(m);
        if (RegQueryValueExW(hk, L"SyncInGameMinutes", nullptr, nullptr, (BYTE*)&m, &sz) == ERROR_SUCCESS)
        {
            g_syncInGameMinutes = (int)m;
            g_synced = true;
        }
    }

    // Alarms
    DWORD data[MAX_ALARMS];
    sz = sizeof(data);
    if (RegQueryValueExW(hk, L"Alarms", nullptr, nullptr, (BYTE*)data, &sz) == ERROR_SUCCESS)
    {
        g_alarmCount = (int)(sz / sizeof(DWORD));
        for (int i = 0; i < g_alarmCount; i++)
        {
            g_alarms[i].targetMinutes = (int)data[i];
            g_alarms[i].fired = false;
        }
    }
    RegCloseKey(hk);
}

static void DoSyncTime(int inGameHour)
{
    g_syncRealTime      = time(nullptr);
    g_syncInGameMinutes = inGameHour * 60;
    g_synced            = true;
    g_prevInGameMinutes = -1;
    for (int i = 0; i < g_alarmCount; i++)
        g_alarms[i].fired = false;
    SaveSyncToRegistry();
}

// ============================================================================
// Constants
// ============================================================================
static constexpr UINT WM_TRAYICON    = WM_USER + 1;
static constexpr UINT IDM_EXIT       = 1001;
static constexpr UINT IDM_STARTUP    = 1002;
static constexpr UINT IDM_SYNC_TIME  = 1003;
static constexpr UINT IDM_ADD_ALARM  = 1004;
static constexpr UINT IDM_CLEAR_ALARMS = 1005;
static constexpr UINT TIMER_REFRESH  = 1;
static constexpr UINT TIMER_ALARMS   = 2;
static constexpr UINT REFRESH_MS     = 10 * 60 * 1000; // 10 min
static constexpr UINT ALARM_CHECK_MS = 5000;            // 5 sec
static constexpr int  POPUP_W        = 380;
static constexpr int  POPUP_PAD      = 10;

// ============================================================================
// Globals
// ============================================================================
static NOTIFYICONDATAW g_nid = {};
static HICON g_hIcon   = nullptr;
static HICON g_hGHIcon = nullptr; // "GH" app icon, shared across windows
static UINT g_taskbarMsg = 0;
static HINSTANCE g_hInst = nullptr;
static HWND g_hPopup = nullptr;
static MoonPhase g_popupPhase = {};

// ============================================================================
// Alarm check
// ============================================================================
static void CheckAlarms(HWND hwnd)
{
    if (!g_synced) return;
    int cur = GetCurrentInGameMinutes();

    // Detect day rollover → re-arm all alarms
    if (g_prevInGameMinutes >= 0 && cur < g_prevInGameMinutes - 30)
    {
        for (int i = 0; i < g_alarmCount; i++)
            g_alarms[i].fired = false;
    }
    g_prevInGameMinutes = cur;

    for (int i = 0; i < g_alarmCount; i++)
    {
        if (g_alarms[i].fired) continue;
        int diff = (cur - g_alarms[i].targetMinutes + 24 * 60) % (24 * 60);
        if (diff < 3) // window: ~3 in-game minutes (~11 real seconds) past target
        {
            g_alarms[i].fired = true;
            int h  = g_alarms[i].targetMinutes / 60;
            int m  = g_alarms[i].targetMinutes % 60;
            int h12 = h % 12; if (h12 == 0) h12 = 12;
            const wchar_t* ampm = (h < 12) ? L"AM" : L"PM";
            wchar_t info[128];
            StringCchPrintfW(info, ARRAYSIZE(info), L"In-game time is now %d:%02d %s", h12, m, ampm);

            NOTIFYICONDATAW nid2 = g_nid;
            nid2.uFlags = NIF_INFO;
            StringCchCopyW(nid2.szInfoTitle, ARRAYSIZE(nid2.szInfoTitle), L"Gorgon Time Alarm");
            StringCchCopyW(nid2.szInfo, ARRAYSIZE(nid2.szInfo), info);
            nid2.dwInfoFlags = NIIF_INFO;
            Shell_NotifyIconW(NIM_MODIFY, &nid2);
        }
    }

    // Keep popup fresh when visible
    if (g_hPopup && IsWindowVisible(g_hPopup))
        InvalidateRect(g_hPopup, nullptr, FALSE);
}

// ============================================================================
// Helpers
// ============================================================================
static void BuildTooltip(wchar_t* buf, int cch, const MoonPhase& m)
{
    if (m.daysToNext < 1.0)
    {
        StringCchPrintfW(buf, cch, L"%s - %.0f hours until %s",
                         m.phaseName, m.daysToNext * 24.0, m.nextMainName);
    }
    else
    {
        StringCchPrintfW(buf, cch, L"%s - %.1f days until %s",
                         m.phaseName, m.daysToNext, m.nextMainName);
    }
}

// ============================================================================
// Tray icon management
// ============================================================================
static void TrayAdd(HWND hwnd)
{
    MoonPhase m = ComputeMoonPhase();
    if (g_hIcon) { DestroyIcon(g_hIcon); g_hIcon = nullptr; }
    g_hIcon = CreateMoonIcon(m.phaseFrac);

    g_nid = {};
    g_nid.cbSize           = sizeof(g_nid);
    g_nid.hWnd             = hwnd;
    g_nid.uID              = 1;
    g_nid.uFlags           = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    g_nid.uCallbackMessage = WM_TRAYICON;
    g_nid.hIcon            = g_hIcon;
    BuildTooltip(g_nid.szTip, ARRAYSIZE(g_nid.szTip), m);
    Shell_NotifyIconW(NIM_ADD, &g_nid);

    g_nid.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &g_nid);
}

static void TrayUpdate()
{
    MoonPhase m = ComputeMoonPhase();
    if (g_hIcon) { DestroyIcon(g_hIcon); g_hIcon = nullptr; }
    g_hIcon = CreateMoonIcon(m.phaseFrac);

    g_nid.uFlags = NIF_ICON | NIF_TIP;
    g_nid.hIcon  = g_hIcon;
    BuildTooltip(g_nid.szTip, ARRAYSIZE(g_nid.szTip), m);
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

static void TrayRemove()
{
    Shell_NotifyIconW(NIM_DELETE, &g_nid);
    if (g_hIcon) { DestroyIcon(g_hIcon); g_hIcon = nullptr; }
}

// ============================================================================
// Startup registry helpers
// ============================================================================
static const wchar_t STARTUP_SUBKEY[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t STARTUP_VALUE[]  = L"MoonPhase";

static bool IsStartupEnabled()
{
    HKEY hk;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, STARTUP_SUBKEY, 0, KEY_READ, &hk) != ERROR_SUCCESS)
        return false;
    bool found = RegQueryValueExW(hk, STARTUP_VALUE, nullptr, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
    RegCloseKey(hk);
    return found;
}

static void SetStartupEnabled(bool enable)
{
    HKEY hk;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, STARTUP_SUBKEY, 0, KEY_WRITE, &hk) != ERROR_SUCCESS)
        return;
    if (enable)
    {
        wchar_t path[MAX_PATH];
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        RegSetValueExW(hk, STARTUP_VALUE, 0, REG_SZ,
                       reinterpret_cast<const BYTE*>(path),
                       static_cast<DWORD>((wcslen(path) + 1) * sizeof(wchar_t)));
    }
    else
    {
        RegDeleteValueW(hk, STARTUP_VALUE);
    }
    RegCloseKey(hk);
}

// ============================================================================
// Right-click context menu
// ============================================================================
static void ShowContextMenu(HWND hwnd, int x, int y)
{
    bool startup = IsStartupEnabled();
    HMENU hMenu = CreatePopupMenu();

    // In-game time section
    AppendMenuW(hMenu, MF_STRING, IDM_SYNC_TIME,     L"Sync In-Game Time...");
    AppendMenuW(hMenu, MF_STRING, IDM_ADD_ALARM,     L"Add Alarm...");
    if (g_alarmCount > 0)
        AppendMenuW(hMenu, MF_STRING, IDM_CLEAR_ALARMS, L"Clear All Alarms");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);

    AppendMenuW(hMenu, MF_STRING | (startup ? MF_CHECKED : 0u), IDM_STARTUP, L"Run at Windows start");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, IDM_EXIT, L"Exit Moon Phase");

    SetForegroundWindow(hwnd);
    TrackPopupMenuEx(hMenu, TPM_RIGHTALIGN | TPM_BOTTOMALIGN | TPM_LEFTBUTTON, x, y, hwnd, nullptr);
    DestroyMenu(hMenu);
}

// ============================================================================
// Sync dialog – enter in-game hour (0-23) + Set button
// ============================================================================
static HWND g_hSyncDlg  = nullptr;
static HWND g_hSyncEdit = nullptr;

static LRESULT CALLBACK SyncDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        HFONT hFont = (HFONT)GetStockObject(DEFAULT_GUI_FONT);

        HWND hLabel = CreateWindowExW(0, L"STATIC",
            L"Enter the in-game hour now showing (0-23):",
            WS_CHILD | WS_VISIBLE, 10, 12, 270, 18, hwnd, nullptr, g_hInst, nullptr);
        SendMessageW(hLabel, WM_SETFONT, (WPARAM)hFont, TRUE);

        g_hSyncEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | ES_NUMBER | ES_AUTOHSCROLL,
            10, 36, 60, 24, hwnd, nullptr, g_hInst, nullptr);
        SendMessageW(g_hSyncEdit, WM_SETFONT, (WPARAM)hFont, TRUE);
        SendMessageW(g_hSyncEdit, EM_LIMITTEXT, 2, 0);

        HWND hSet = CreateWindowExW(0, L"BUTTON", L"Set",
            WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            80, 35, 60, 26, hwnd, (HMENU)IDOK, g_hInst, nullptr);
        SendMessageW(hSet, WM_SETFONT, (WPARAM)hFont, TRUE);

        HWND hCancel = CreateWindowExW(0, L"BUTTON", L"Cancel",
            WS_CHILD | WS_VISIBLE,
            150, 35, 70, 26, hwnd, (HMENU)IDCANCEL, g_hInst, nullptr);
        SendMessageW(hCancel, WM_SETFONT, (WPARAM)hFont, TRUE);

        SetFocus(g_hSyncEdit);
        return 0;
    }

    case WM_COMMAND:
        if (LOWORD(wParam) == IDOK)
        {
            wchar_t buf[8];
            GetWindowTextW(g_hSyncEdit, buf, ARRAYSIZE(buf));
            int h = _wtoi(buf);
            if (h >= 0 && h <= 23)
            {
                DoSyncTime(h);
                DestroyWindow(hwnd);
            }
            else
            {
                MessageBoxW(hwnd, L"Please enter a value between 0 and 23.",
                            L"Invalid Hour", MB_OK | MB_ICONWARNING);
            }
        }
        else if (LOWORD(wParam) == IDCANCEL)
        {
            DestroyWindow(hwnd);
        }
        return 0;

    case WM_KEYDOWN:
        if (wParam == VK_ESCAPE) DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        g_hSyncDlg  = nullptr;
        g_hSyncEdit = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void ShowSyncDialog()
{
    if (g_hSyncDlg) { SetForegroundWindow(g_hSyncDlg); return; }

    static bool registered = false;
    if (!registered)
    {
        WNDCLASSEXW wc = {};
        wc.cbSize        = sizeof(wc);
        wc.lpfnWndProc   = SyncDlgProc;
        wc.hInstance     = g_hInst;
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.hCursor       = LoadCursor(nullptr, IDC_ARROW);
        wc.lpszClassName = L"GorgonSyncDlg";
        RegisterClassExW(&wc);
        registered = true;
    }

    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int dlgW = 240, dlgH = 100;
    int x = wa.right  - dlgW - 8;
    int y = wa.bottom - dlgH - 8;

    g_hSyncDlg = CreateWindowExW(WS_EX_TOPMOST | WS_EX_DLGMODALFRAME,
        L"GorgonSyncDlg", L"Sync In-Game Time",
        WS_CAPTION | WS_SYSMENU,
        x, y, dlgW, dlgH, nullptr, nullptr, g_hInst, nullptr);
    ShowWindow(g_hSyncDlg, SW_SHOW);
    SetForegroundWindow(g_hSyncDlg);
}

// ============================================================================
// Alarm dialog – enter in-game alarm time (HH or HH:MM)
// ============================================================================
static HWND g_hAlarmDlg  = nullptr;
static HWND g_hAlarmEdit = nullptr;

static LRESULT CALLBACK AlarmDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_CREATE:
    {
        HFONT hFont = (HFONT)GetStockObject(DEFAULT_GUI_FONT);

        HWND hLabel = CreateWindowExW(0, L"STATIC",
            L"Alarm time (HH or HH:MM, 0-23 hours):",
            WS_CHILD | WS_VISIBLE, 10, 12, 270, 18, hwnd, nullptr, g_hInst, nullptr);
        SendMessageW(hLabel, WM_SETFONT, (WPARAM)hFont, TRUE);

        g_hAlarmEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"20:00",
            WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
            10, 36, 80, 24, hwnd, nullptr, g_hInst, nullptr);
        SendMessageW(g_hAlarmEdit, WM_SETFONT, (WPARAM)hFont, TRUE);
        SendMessageW(g_hAlarmEdit, EM_LIMITTEXT, 5, 0);

        HWND hSet = CreateWindowExW(0, L"BUTTON", L"Add",
            WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
            100, 35, 60, 26, hwnd, (HMENU)IDOK, g_hInst, nullptr);
        SendMessageW(hSet, WM_SETFONT, (WPARAM)hFont, TRUE);

        HWND hCancel = CreateWindowExW(0, L"BUTTON", L"Cancel",
            WS_CHILD | WS_VISIBLE,
            170, 35, 70, 26, hwnd, (HMENU)IDCANCEL, g_hInst, nullptr);
        SendMessageW(hCancel, WM_SETFONT, (WPARAM)hFont, TRUE);

        SetFocus(g_hAlarmEdit);
        SendMessageW(g_hAlarmEdit, EM_SETSEL, 0, -1);
        return 0;
    }

    case WM_COMMAND:
        if (LOWORD(wParam) == IDOK)
        {
            wchar_t buf[16];
            GetWindowTextW(g_hAlarmEdit, buf, ARRAYSIZE(buf));
            int h = -1, m = 0;
            if (swscanf_s(buf, L"%d:%d", &h, &m) < 1)
                swscanf_s(buf, L"%d", &h);

            if (h >= 0 && h <= 23 && m >= 0 && m <= 59)
            {
                if (g_alarmCount < MAX_ALARMS)
                {
                    g_alarms[g_alarmCount].targetMinutes = h * 60 + m;
                    g_alarms[g_alarmCount].fired         = false;
                    g_alarmCount++;
                    SaveAlarmsToRegistry();
                }
                DestroyWindow(hwnd);
            }
            else
            {
                MessageBoxW(hwnd, L"Enter a time like \"20\" or \"20:30\".",
                            L"Invalid Time", MB_OK | MB_ICONWARNING);
            }
        }
        else if (LOWORD(wParam) == IDCANCEL)
        {
            DestroyWindow(hwnd);
        }
        return 0;

    case WM_DESTROY:
        g_hAlarmDlg  = nullptr;
        g_hAlarmEdit = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void ShowAlarmDialog()
{
    if (g_hAlarmDlg) { SetForegroundWindow(g_hAlarmDlg); return; }

    static bool registered = false;
    if (!registered)
    {
        WNDCLASSEXW wc = {};
        wc.cbSize        = sizeof(wc);
        wc.lpfnWndProc   = AlarmDlgProc;
        wc.hInstance     = g_hInst;
        wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
        wc.hCursor       = LoadCursor(nullptr, IDC_ARROW);
        wc.lpszClassName = L"GorgonAlarmDlg";
        RegisterClassExW(&wc);
        registered = true;
    }

    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int dlgW = 254, dlgH = 100;
    int x = wa.right  - dlgW - 8;
    int y = wa.bottom - dlgH - 8;

    g_hAlarmDlg = CreateWindowExW(WS_EX_TOPMOST | WS_EX_DLGMODALFRAME,
        L"GorgonAlarmDlg", L"Add In-Game Alarm",
        WS_CAPTION | WS_SYSMENU,
        x, y, dlgW, dlgH, nullptr, nullptr, g_hInst, nullptr);
    ShowWindow(g_hAlarmDlg, SW_SHOW);
    SetForegroundWindow(g_hAlarmDlg);
}

// ============================================================================
// Custom hover popup
// ============================================================================
static void CreatePopupFonts(HFONT* phNorm, HFONT* phBold)
{
    NONCLIENTMETRICSW ncm = {};
    ncm.cbSize = sizeof(ncm);
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0);
    *phNorm = CreateFontIndirectW(&ncm.lfMessageFont);
    ncm.lfMessageFont.lfWeight = FW_BOLD;
    *phBold = CreateFontIndirectW(&ncm.lfMessageFont);
}

static int TextBlock(HDC hdc, int x, int y, int w, const wchar_t* text, COLORREF col, HFONT font, bool paint)
{
    HFONT prev = (HFONT)SelectObject(hdc, font);
    SetTextColor(hdc, col);
    RECT r = { x, y, x + w, y + 2000 };
    UINT flags = DT_LEFT | DT_WORDBREAK | (paint ? 0u : DT_CALCRECT);
    int h = DrawTextW(hdc, text, -1, &r, flags);
    SelectObject(hdc, prev);
    return h;
}

static int DrawMushroomLines(HDC hdc, int x, int y, int w, const wchar_t* csv, COLORREF col, HFONT font, bool paint)
{
    wchar_t buf[512];
    StringCchCopyW(buf, ARRAYSIZE(buf), csv);

    HFONT prev = (HFONT)SelectObject(hdc, font);
    SetTextColor(hdc, col);
    SetBkMode(hdc, TRANSPARENT);

    TEXTMETRICW tm;
    GetTextMetricsW(hdc, &tm);
    int lineH  = tm.tmHeight + 2;
    int totalH = 0;

    wchar_t* ctx = nullptr;
    wchar_t* tok = wcstok_s(buf, L",", &ctx);
    while (tok)
    {
        while (*tok == L' ') tok++;
        const MushroomDetails* det = FindMushroomDetails(tok);
        wchar_t line[80];
        if (det)
            StringCchPrintfW(line, ARRAYSIZE(line), L"%s (%d, %s)", tok, det->level, det->veryWellIn);
        else
            StringCchCopyW(line, ARRAYSIZE(line), tok);
        if (paint)
            TextOutW(hdc, x, y + totalH, line, (int)wcslen(line));
        totalH += lineH;
        tok = wcstok_s(nullptr, L",", &ctx);
    }
    SelectObject(hdc, prev);
    return totalH;
}

static int LayoutPopup(HDC hdc, bool paint, const MoonPhase& m)
{
    const MushroomData& shrooms = MUSHROOM_DATA[m.phaseIndex];
    const int iw = POPUP_W - POPUP_PAD * 2;

    HFONT hNorm, hBold;
    CreatePopupFonts(&hNorm, &hBold);
    SetBkMode(hdc, TRANSPARENT);

    int y = POPUP_PAD;

    // ---- In-game time block (shown when synced) ----
    if (g_synced)
    {
        int igMins = GetCurrentInGameMinutes();
        int igH    = igMins / 60;
        int igM    = igMins % 60;
        int h12    = igH % 12; if (h12 == 0) h12 = 12;
        const wchar_t* ampm = (igH < 12) ? L"AM" : L"PM";

        wchar_t igLine[64];
        StringCchPrintfW(igLine, ARRAYSIZE(igLine), L"In-Game Time: %d:%02d %s", h12, igM, ampm);
        y += TextBlock(hdc, POPUP_PAD, y, iw, igLine, RGB(0, 90, 190), hBold, paint) + 2;

        // Active alarms
        for (int i = 0; i < g_alarmCount; i++)
        {
            if (g_alarms[i].fired) continue;
            int ah   = g_alarms[i].targetMinutes / 60;
            int am   = g_alarms[i].targetMinutes % 60;
            int ah12 = ah % 12; if (ah12 == 0) ah12 = 12;
            const wchar_t* aAmpm = (ah < 12) ? L"AM" : L"PM";
            wchar_t aLine[64];
            StringCchPrintfW(aLine, ARRAYSIZE(aLine), L"[Alarm] %d:%02d %s", ah12, am, aAmpm);
            y += TextBlock(hdc, POPUP_PAD, y, iw, aLine, RGB(180, 80, 0), hNorm, paint) + 1;
        }

        // Thin separator
        if (paint)
        {
            HPEN hp = CreatePen(PS_SOLID, 1, RGB(190, 210, 240));
            HPEN ho = (HPEN)SelectObject(hdc, hp);
            MoveToEx(hdc, POPUP_PAD, y + 3, nullptr);
            LineTo(hdc, POPUP_W - POPUP_PAD, y + 3);
            SelectObject(hdc, ho);
            DeleteObject(hp);
        }
        y += 8;
    }

    // ---- Phase name ----
    wchar_t header[128];
    StringCchPrintfW(header, ARRAYSIZE(header), L"%s", m.phaseName);
    y += TextBlock(hdc, POPUP_PAD, y, iw, header, RGB(0, 0, 0), hBold, paint) + 4;

    // Age / illumination
    wchar_t info[128];
    StringCchPrintfW(info, ARRAYSIZE(info),
        L"Age: %.1f / %.1f days | Illumination: %.0f%%",
        m.age, SYNODIC_PERIOD, m.illumination * 100.0);
    y += TextBlock(hdc, POPUP_PAD, y, iw, info, RGB(90, 90, 90), hNorm, paint) + 2;

    // Hours until next phase
    wchar_t nextPhaseInfo[128];
    {
        int npHours = (int)m.hoursToNextPhase;
        int npMins  = (int)((m.hoursToNextPhase - npHours) * 60.0);
        StringCchPrintfW(nextPhaseInfo, ARRAYSIZE(nextPhaseInfo),
            L"%d hours %d min until %s", npHours, npMins, m.nextPhaseName);
    }
    y += TextBlock(hdc, POPUP_PAD, y, iw, nextPhaseInfo, RGB(90, 90, 90), hNorm, paint) + 2;

    // Next full moon
    wchar_t fullMoonInfo[128];
    {
        struct tm localFM{};
        localtime_s(&localFM, &m.nextFullMoonTime);
        wchar_t fmBuf[64];
        wcsftime(fmBuf, ARRAYSIZE(fmBuf), L"%d %b %Y  %H:%M", &localFM);
        StringCchPrintfW(fullMoonInfo, ARRAYSIZE(fullMoonInfo), L"Next Full Moon: %s (local)", fmBuf);
    }
    y += TextBlock(hdc, POPUP_PAD, y, iw, fullMoonInfo, RGB(90, 90, 90), hNorm, paint) + 6;

    // Progress bar
    {
        double totalH   = m.hoursFromPhaseStart + m.hoursToNextPhase;
        double progress = (totalH > 0.0) ? (m.hoursFromPhaseStart / totalH) : 0.0;
        if (progress < 0.0) progress = 0.0;
        if (progress > 1.0) progress = 1.0;

        const int barH = 10;
        if (paint)
        {
            RECT track = { POPUP_PAD, y, POPUP_PAD + iw, y + barH };
            HBRUSH hTrack = CreateSolidBrush(RGB(220, 220, 220));
            FillRect(hdc, &track, hTrack);
            DeleteObject(hTrack);

            int fillW = (int)(iw * progress);
            if (fillW > 0)
            {
                RECT fillR = { POPUP_PAD, y, POPUP_PAD + fillW, y + barH };
                HBRUSH hFill = CreateSolidBrush(RGB(255, 180, 40));
                FillRect(hdc, &fillR, hFill);
                DeleteObject(hFill);
            }

            HPEN hBarPen = CreatePen(PS_SOLID, 1, RGB(180, 180, 180));
            HPEN hBarOld = (HPEN)SelectObject(hdc, hBarPen);
            SelectObject(hdc, (HBRUSH)GetStockObject(NULL_BRUSH));
            Rectangle(hdc, POPUP_PAD, y, POPUP_PAD + iw, y + barH);
            SelectObject(hdc, hBarOld);
            DeleteObject(hBarPen);
        }
        y += barH + 6;
    }

    // Separator
    if (paint)
    {
        HPEN hPen = CreatePen(PS_SOLID, 1, RGB(210, 210, 210));
        HPEN hOld = (HPEN)SelectObject(hdc, hPen);
        MoveToEx(hdc, POPUP_PAD, y, nullptr);
        LineTo(hdc, POPUP_W - POPUP_PAD, y);
        SelectObject(hdc, hOld);
        DeleteObject(hPen);
    }
    y += 8;

    // Mushroom lists
    y += TextBlock(hdc, POPUP_PAD, y, iw, L"Grows well:", RGB(0, 140, 0), hBold, paint) + 1;
    y += DrawMushroomLines(hdc, POPUP_PAD + 12, y, iw - 12, shrooms.robustly, RGB(0, 140, 0), hBold, paint) + 6;

    y += TextBlock(hdc, POPUP_PAD, y, iw, L"Grows poorly:", RGB(190, 0, 0), hNorm, paint) + 1;
    y += DrawMushroomLines(hdc, POPUP_PAD + 12, y, iw - 12, shrooms.poorly, RGB(190, 0, 0), hNorm, paint) + POPUP_PAD;

    DeleteObject(hNorm);
    DeleteObject(hBold);
    return y;
}

static LRESULT CALLBACK PopupWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        FillRect(hdc, &rc, (HBRUSH)GetStockObject(WHITE_BRUSH));
        LayoutPopup(hdc, true, g_popupPhase);
        EndPaint(hwnd, &ps);
        return 0;
    }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void ShowPopup(const MoonPhase& m)
{
    g_popupPhase = m;

    HDC hdcScreen = GetDC(nullptr);
    HDC hdcMem    = CreateCompatibleDC(hdcScreen);
    ReleaseDC(nullptr, hdcScreen);
    int clientH = LayoutPopup(hdcMem, false, m);
    DeleteDC(hdcMem);

    RECT adj = { 0, 0, POPUP_W, clientH };
    AdjustWindowRectEx(&adj, WS_POPUP | WS_BORDER, FALSE, WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
    int ww = adj.right - adj.left;
    int wh = adj.bottom - adj.top;

    RECT wa;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &wa, 0);
    int x = wa.right  - ww - 4;
    int y = wa.bottom - wh - 4;

    if (!g_hPopup)
    {
        g_hPopup = CreateWindowExW(
            WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            L"MoonPhasePopup", nullptr,
            WS_POPUP | WS_BORDER,
            x, y, ww, wh, nullptr, nullptr, g_hInst, nullptr);
    }
    else
    {
        SetWindowPos(g_hPopup, HWND_TOPMOST, x, y, ww, wh, SWP_NOACTIVATE);
    }
    ShowWindow(g_hPopup, SW_SHOWNOACTIVATE);
    UpdateWindow(g_hPopup);
}

static void HidePopup()
{
    if (g_hPopup) ShowWindow(g_hPopup, SW_HIDE);
}

// ============================================================================
// Moon phase chart
// ============================================================================
static HWND g_hChart = nullptr;

static const wchar_t* const CHART_PHASE_NAMES[8] = {
    L"New Moon",       L"Waxing Crescent", L"First Quarter",  L"Waxing Gibbous",
    L"Full Moon",      L"Waning Gibbous",  L"Last Quarter",   L"Waning Crescent"
};

static void DrawNameColumn(HDC hdc, const wchar_t* csv, int cx, int cy, HFONT font, COLORREF col)
{
    wchar_t buf[256];
    StringCchCopyW(buf, ARRAYSIZE(buf), csv);

    HFONT prev = (HFONT)SelectObject(hdc, font);
    SetTextColor(hdc, col);
    SetBkMode(hdc, TRANSPARENT);

    TEXTMETRICW tm;
    GetTextMetricsW(hdc, &tm);
    int lineH = tm.tmHeight + 1;

    int n = 1;
    for (const wchar_t* p = buf; *p; ++p) if (*p == L',') ++n;

    int y = cy - (n * lineH) / 2;
    wchar_t* ctx = nullptr;
    wchar_t* tok = wcstok_s(buf, L",", &ctx);
    while (tok)
    {
        while (*tok == L' ') tok++;
        int len = (int)wcslen(tok);
        SIZE sz;
        GetTextExtentPoint32W(hdc, tok, len, &sz);
        TextOutW(hdc, cx - sz.cx / 2, y, tok, len);
        y += lineH;
        tok = wcstok_s(nullptr, L",", &ctx);
    }
    SelectObject(hdc, prev);
}

static void DrawMoonChart(HDC hdc, RECT rc, const MoonPhase& m)
{
    static const double PI = 3.14159265358979;

    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    int cx = rc.left + w / 2;
    int cy = rc.top  + h / 2;
    int R  = std::min(w, h) * 40 / 100;
    int Rm = R * 57 / 100;

    HBRUSH bgBr = CreateSolidBrush(RGB(196, 162, 112));
    FillRect(hdc, &rc, bgBr);
    DeleteObject(bgBr);
    SetBkMode(hdc, TRANSPARENT);

    HPEN   penBlk = CreatePen(PS_SOLID, 2, RGB(30, 30, 30));
    HBRUSH brGrn  = CreateSolidBrush(RGB(100, 185, 80));
    HBRUSH brRed  = CreateSolidBrush(RGB(215, 75, 55));

    SelectObject(hdc, brGrn);
    SelectObject(hdc, (HPEN)GetStockObject(NULL_PEN));
    Ellipse(hdc, cx-R, cy-R, cx+R+1, cy+R+1);

    SelectObject(hdc, penBlk);
    for (int i = 0; i < 8; ++i)
    {
        double a = (i * 45.0 + 22.5) * PI / 180.0;
        MoveToEx(hdc, cx, cy, nullptr);
        LineTo(hdc, cx + (int)(R * sin(a)), cy - (int)(R * cos(a)));
    }

    SelectObject(hdc, brRed);
    SelectObject(hdc, (HPEN)GetStockObject(NULL_PEN));
    Ellipse(hdc, cx-Rm, cy-Rm, cx+Rm+1, cy+Rm+1);

    SelectObject(hdc, penBlk);
    for (int i = 0; i < 8; ++i)
    {
        double a = (i * 45.0 + 22.5) * PI / 180.0;
        MoveToEx(hdc, cx, cy, nullptr);
        LineTo(hdc, cx + (int)(R * sin(a)), cy - (int)(R * cos(a)));
    }

    SelectObject(hdc, (HBRUSH)GetStockObject(NULL_BRUSH));
    Ellipse(hdc, cx-R,  cy-R,  cx+R+1,  cy+R+1);
    Ellipse(hdc, cx-Rm, cy-Rm, cx+Rm+1, cy+Rm+1);

    HFONT hPhaseF  = CreateFontW(-13, 0, 0, 0, FW_BOLD,   FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    HFONT hRobustF = CreateFontW(-10, 0, 0, 0, FW_BOLD,   FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    HFONT hPoorF   = CreateFontW(-10, 0, 0, 0, FW_BOLD,   FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    HFONT hLegF    = CreateFontW(-11, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");

    for (int slot = 0; slot < 8; ++slot)
    {
        int    idx = (slot + 4) % 8;
        double ad  = slot * 45.0;
        double ar  = ad * PI / 180.0;
        double sa  = sin(ar), ca = cos(ar);

        {
            int lx = cx + (int)((R + 50) * sa);
            int ly = cy - (int)((R + 50) * ca);
            HFONT prev = (HFONT)SelectObject(hdc, hPhaseF);
            SetTextColor(hdc, RGB(0, 0, 0));
            RECT mr = { lx - 60, 0, lx + 60, 200 };
            DrawTextW(hdc, CHART_PHASE_NAMES[idx], -1, &mr, DT_CENTER | DT_WORDBREAK | DT_CALCRECT);
            int th = mr.bottom - mr.top;
            RECT dr = { lx - 60, ly - th / 2, lx + 60, ly + th / 2 + 1 };
            DrawTextW(hdc, CHART_PHASE_NAMES[idx], -1, &dr, DT_CENTER | DT_WORDBREAK);
            SelectObject(hdc, prev);
        }
        {
            int ox = cx + (int)((R + Rm) / 2 * sa);
            int oy = cy - (int)((R + Rm) / 2 * ca);
            DrawNameColumn(hdc, MUSHROOM_DATA[idx].robustly, ox, oy, hRobustF, RGB(0, 70, 0));
        }
        {
            int ix = cx + (int)(Rm * 0.7 * sa);
            int iy = cy - (int)(Rm * 0.7 * ca);
            DrawNameColumn(hdc, MUSHROOM_DATA[idx].poorly, ix, iy, hPoorF, RGB(110, 0, 0));
        }
    }

    {
        HFONT prev = (HFONT)SelectObject(hdc, hLegF);
        SetTextColor(hdc, RGB(0, 0, 0));
        int lx = rc.left + 10, ly = rc.top + 10;

        HBRUSH swBr = CreateSolidBrush(RGB(100, 185, 80));
        RECT sw = { lx, ly + 1, lx + 14, ly + 13 };
        FillRect(hdc, &sw, swBr); FrameRect(hdc, &sw, (HBRUSH)GetStockObject(BLACK_BRUSH));
        DeleteObject(swBr);
        TextOutW(hdc, lx + 18, ly, L"Outer Ring: Grows Robustly", 26);

        ly += 16;
        swBr = CreateSolidBrush(RGB(215, 75, 55));
        sw = { lx, ly + 1, lx + 14, ly + 13 };
        FillRect(hdc, &sw, swBr); FrameRect(hdc, &sw, (HBRUSH)GetStockObject(BLACK_BRUSH));
        DeleteObject(swBr);
        TextOutW(hdc, lx + 18, ly, L"Inner Ring: Grows Poorly", 24);

        SelectObject(hdc, prev);
    }

    {
        int    slot    = (m.phaseIndex + 4) % 8;
        double startCw = slot * 45.0 - 22.5;
        auto   gdiStart = static_cast<FLOAT>(90.0 - startCw);

        HPEN hWhi = CreatePen(PS_SOLID, 4, RGB(255, 255, 255));
        HPEN hOld = (HPEN)SelectObject(hdc, hWhi);
        SelectObject(hdc, (HBRUSH)GetStockObject(NULL_BRUSH));
        BeginPath(hdc);
        MoveToEx(hdc, cx, cy, nullptr);
        AngleArc(hdc, cx, cy, static_cast<FLOAT>(R), gdiStart, -45.0f);
        LineTo(hdc, cx, cy);
        EndPath(hdc);
        StrokePath(hdc);
        SelectObject(hdc, hOld);
        DeleteObject(hWhi);
    }

    {
        int    slot      = (m.phaseIndex + 4) % 8;
        double totalH    = m.hoursFromPhaseStart + m.hoursToNextPhase;
        double progress  = (totalH > 0.0) ? (m.hoursFromPhaseStart / totalH) : 0.0;
        double markerCw  = slot * 45.0 - 22.5 + progress * 45.0;
        double markerRad = markerCw * PI / 180.0;
        int mx = cx + (int)(R * sin(markerRad));
        int my = cy - (int)(R * cos(markerRad));
        const int mr = 8;

        HBRUSH hMkBr   = CreateSolidBrush(RGB(255, 230, 80));
        HPEN   hMkPen  = CreatePen(PS_SOLID, 2, RGB(30, 30, 30));
        HPEN   hMkOld  = (HPEN)SelectObject(hdc, hMkPen);
        HBRUSH hMkBrOld = (HBRUSH)SelectObject(hdc, hMkBr);
        Ellipse(hdc, mx - mr, my - mr, mx + mr + 1, my + mr + 1);
        SelectObject(hdc, hMkOld);
        SelectObject(hdc, hMkBrOld);
        DeleteObject(hMkBr);
        DeleteObject(hMkPen);
    }

    {
        static const wchar_t* DONATION_TEXT = L"Version 1.2 - Enjoying the tool? In-game donations are always appreciated - FistFyre@Arisetu";
        HFONT prev = (HFONT)SelectObject(hdc, hLegF);
        SetTextColor(hdc, RGB(60, 60, 60));
        SetBkMode(hdc, TRANSPARENT);
        SIZE sz;
        GetTextExtentPoint32W(hdc, DONATION_TEXT, (int)wcslen(DONATION_TEXT), &sz);
        TextOutW(hdc, cx - sz.cx / 2, rc.bottom - sz.cy - 6, DONATION_TEXT, (int)wcslen(DONATION_TEXT));
        SelectObject(hdc, prev);
    }

    DeleteObject(hPhaseF); DeleteObject(hRobustF);
    DeleteObject(hPoorF);  DeleteObject(hLegF);
    DeleteObject(penBlk);  DeleteObject(brGrn); DeleteObject(brRed);
}

static LRESULT CALLBACK ChartWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg)
    {
    case WM_SIZE:
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
    {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        HDC     memDC  = CreateCompatibleDC(hdc);
        HBITMAP bmp    = CreateCompatibleBitmap(hdc, rc.right, rc.bottom);
        HBITMAP oldBmp = (HBITMAP)SelectObject(memDC, bmp);
        MoonPhase chartPhase = ComputeMoonPhase();
        DrawMoonChart(memDC, rc, chartPhase);
        BitBlt(hdc, 0, 0, rc.right, rc.bottom, memDC, 0, 0, SRCCOPY);
        SelectObject(memDC, oldBmp);
        DeleteObject(bmp);
        DeleteDC(memDC);
        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_DESTROY:
        g_hChart = nullptr;
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

static void ShowChart()
{
    if (g_hChart) { ShowWindow(g_hChart, SW_RESTORE); SetForegroundWindow(g_hChart); return; }
    g_hChart = CreateWindowExW(0, L"MoonPhaseChart", L"Mushroom Farming",
                               WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, 900, 940,
                               nullptr, nullptr, g_hInst, nullptr);
    if (g_hGHIcon)
    {
        HICON hLarge = (HICON)LoadImageW(g_hInst, MAKEINTRESOURCEW(IDI_APPICON),
                                         IMAGE_ICON, 48, 48, LR_DEFAULTCOLOR);
        SendMessageW(g_hChart, WM_SETICON, ICON_BIG,   (LPARAM)(hLarge ? hLarge : g_hGHIcon));
        SendMessageW(g_hChart, WM_SETICON, ICON_SMALL, (LPARAM)g_hGHIcon);
    }
    ShowWindow(g_hChart, SW_SHOW);
    UpdateWindow(g_hChart);
}

// ============================================================================
// Window procedure
// ============================================================================
static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    if (msg == g_taskbarMsg && g_taskbarMsg != 0)
    {
        TrayAdd(hwnd);
        return 0;
    }

    switch (msg)
    {
    case WM_TRAYICON:
        switch (LOWORD(lParam))
        {
        case WM_LBUTTONDBLCLK:
            ShowChart();
            break;

        case WM_RBUTTONUP:
        case NIN_KEYSELECT:
            ShowContextMenu(hwnd, LOWORD(wParam), HIWORD(wParam));
            break;

        case NIN_POPUPOPEN:
        {
            MoonPhase m = ComputeMoonPhase();
            ShowPopup(m);
            break;
        }

        case NIN_POPUPCLOSE:
            HidePopup();
            break;
        }
        return 0;

    case WM_COMMAND:
        if (LOWORD(wParam) == IDM_EXIT)
        {
            DestroyWindow(hwnd);
        }
        else if (LOWORD(wParam) == IDM_STARTUP)
        {
            SetStartupEnabled(!IsStartupEnabled());
        }
        else if (LOWORD(wParam) == IDM_SYNC_TIME)
        {
            ShowSyncDialog();
        }
        else if (LOWORD(wParam) == IDM_ADD_ALARM)
        {
            ShowAlarmDialog();
        }
        else if (LOWORD(wParam) == IDM_CLEAR_ALARMS)
        {
            g_alarmCount = 0;
            SaveAlarmsToRegistry();
        }
        return 0;

    case WM_TIMER:
        if (wParam == TIMER_REFRESH)
            TrayUpdate();
        else if (wParam == TIMER_ALARMS)
            CheckAlarms(hwnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd, TIMER_REFRESH);
        KillTimer(hwnd, TIMER_ALARMS);
        TrayRemove();
        if (g_hPopup) { DestroyWindow(g_hPopup); g_hPopup = nullptr; }
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ============================================================================
// Entry point
// ============================================================================
int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR, int)
{
    g_hInst = hInst;

    HANDLE hMutex = CreateMutexW(nullptr, TRUE, L"GorgonHelperTray_v1_SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        if (hMutex) CloseHandle(hMutex);
        return 0;
    }

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    g_taskbarMsg = RegisterWindowMessageW(L"TaskbarCreated");

    // Load persisted sync + alarms
    LoadRegistryState();

    // GH app icon – loaded from embedded resource (also sets the .exe icon in Explorer)
    g_hGHIcon = (HICON)LoadImageW(hInst, MAKEINTRESOURCEW(IDI_APPICON),
                                  IMAGE_ICON, 32, 32, LR_DEFAULTCOLOR);

    // Main tray window class
    WNDCLASSEXW wc = {};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInst;
    wc.lpszClassName = L"GorgonHelperTray_WndClass";
    if (!RegisterClassExW(&wc)) return 1;

    // Popup window class
    WNDCLASSEXW wcp = {};
    wcp.cbSize        = sizeof(wcp);
    wcp.lpfnWndProc   = PopupWndProc;
    wcp.hInstance     = hInst;
    wcp.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    wcp.lpszClassName = L"MoonPhasePopup";
    RegisterClassExW(&wcp);

    // Chart window class  (GH icon on title bar + alt-tab)
    WNDCLASSEXW wcc = {};
    wcc.cbSize        = sizeof(wcc);
    wcc.lpfnWndProc   = ChartWndProc;
    wcc.hInstance     = hInst;
    wcc.hIcon         = g_hGHIcon;
    wcc.hIconSm       = g_hGHIcon;
    wcc.hbrBackground = (HBRUSH)GetStockObject(WHITE_BRUSH);
    wcc.lpszClassName = L"MoonPhaseChart";
    RegisterClassExW(&wcc);

    HWND hwnd = CreateWindowExW(0, L"GorgonHelperTray_WndClass", L"Gorgon Helper Tray",
                                0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, hInst, nullptr);
    if (!hwnd) return 1;

    TrayAdd(hwnd);
    SetTimer(hwnd, TIMER_REFRESH, REFRESH_MS, nullptr);
    SetTimer(hwnd, TIMER_ALARMS,  ALARM_CHECK_MS, nullptr);

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0)
    {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_hGHIcon) { DestroyIcon(g_hGHIcon); g_hGHIcon = nullptr; }
    if (hMutex) CloseHandle(hMutex);
    return static_cast<int>(msg.wParam);
}
