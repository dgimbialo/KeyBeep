// KeyBeep - plays a configurable sound on a global hotkey (tray application)
// Pure WinAPI + MIDI — no external dependencies, Windows 10/11 x64
// Build: see build.bat  (requires Visual Studio 2017/2019/2022)
// Install path: %LOCALAPPDATA%\KeyBeep\KeyBeep.exe
// Settings:    HKCU\Software\KeyBeep
// Autostart:   HKCU\Software\Microsoft\Windows\CurrentVersion\Run

#define WIN32_LEAN_AND_MEAN
#define UNICODE
#define _UNICODE
#include <windows.h>
#include "resource.h"
#include <shellapi.h>
#include <shlobj.h>
#include <mmsystem.h>
#include <commctrl.h>
#include <strsafe.h>
#include <math.h>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "kernel32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "gdi32.lib")
#pragma comment(lib, "advapi32.lib")

// ---- Constants ----
#define WM_TRAYICON         (WM_USER + 1)
#define IDI_TRAY            1
#define ID_TRAY_SHOW        2001
#define ID_TRAY_EXIT        2002
#define ID_TRAY_AUTOSTART   2003
#define ID_TRAY_INSTALL     2004
#define ID_TRAY_UNINSTALL   2005
#define ID_TRAY_OPENLOG     2006
#define ID_BTN_SET_KEY      3001
#define ID_BTN_TEST         3002
#define ID_BTN_CLEAR        3003
#define ID_COMBO_SOUND      3004
#define ID_STATIC_HOTKEY    3005
#define ID_CHECK_CTRL       3006
#define ID_CHECK_ALT        3007
#define ID_CHECK_SHIFT      3008
#define ID_CHECK_WIN        3009
#define ID_CHECK_SWITCH     3010
#define ID_CHECK_PERLANG    3011
#define ID_COMBO_LANG_BASE  3100        // + language index
#define ID_BTN_LANG_TEST_BASE 3200      // + language index
#define MAX_LANGS           8
#define TIMER_WAITING_KEY   4001
#define TIMER_VERIFY_LANG   4002
#define WM_APP_SWITCH_START (WM_USER + 11)

// Language switch verification: runs only after a hotkey press. Checks every
// VERIFY_INTERVAL_MS and stops at the first check that sees the new language;
// while it is still wrong the request is re-sent, for at most VERIFY_WINDOW_MS.
#define VERIFY_INTERVAL_MS  60
#define VERIFY_WINDOW_MS    2000
#define VERIFY_MAX_CHECKS   ((VERIFY_WINDOW_MS + VERIFY_INTERVAL_MS - 1) / VERIFY_INTERVAL_MS)

// ---- Sounds ----
// Every sound is played on the MIDI Out device (Microsoft GS Wavetable Synth by
// default) with a General MIDI instrument. Each instrument gets its own MIDI
// channel at startup, so playing a sound never sends a Program Change.
#define DRUMS 0xFF                  // GM percussion channel (MIDI channel 10)

struct SoundNote {
    BYTE key;                       // MIDI note (60 = C4), or GM drum key on DRUMS
    BYTE vel;                       // velocity 1-127
    WORD startMs;                   // offset from the start of the sound
    WORD lenMs;                     // time until Note Off (bells keep ringing until then)
};

struct SoundDef {
    const wchar_t* name;
    BYTE program;                   // GM program 0-127 (0-based), or DRUMS
    BYTE reverb;                    // CC#91 reverb send for the instrument's channel
    int  noteCount;
    SoundNote notes[4];
};

// The index is the value saved in HKCU\Software\KeyBeep\Sound: only append.
static const SoundDef SOUNDS[] = {
    { L"Beep low (400Hz)",        80,  0, 1, {{67, 110,   0,  80}} },
    { L"Beep medium (800Hz)",     80,  0, 1, {{79, 110,   0,  80}} },
    { L"Beep high (1200Hz)",      80,  0, 1, {{86, 110,   0,  80}} },
    { L"Double Beep",             80,  0, 2, {{79, 110,   0,  60}, {83, 110,  90,  60}} },
    { L"Music box: two notes",    10, 50, 2, {{84, 100,   0, 500}, {91, 100,  90, 600}} },
    { L"Celesta: soft chime",      8, 50, 1, {{88, 100,   0, 500}} },
    { L"Glockenspiel: ding",       9, 40, 1, {{84,  90,   0, 450}} },
    { L"Vibraphone: warm",        11, 50, 1, {{76, 100,   0, 600}} },
    { L"Vibraphone: ding-dong",   11, 50, 2, {{79, 100,   0, 300}, {76, 100, 180, 600}} },
    { L"Marimba: tap",            12, 30, 1, {{72, 110,   0, 300}} },
    { L"Marimba: up",             12, 30, 2, {{72, 110,   0, 250}, {79, 110,  80, 300}} },
    { L"Kalimba: pluck",         108, 40, 1, {{79, 110,   0, 400}} },
    { L"Harp: arpeggio",          46, 50, 3, {{72, 100,   0, 600}, {76, 100,  45, 600}, {79, 100,  90, 700}} },
    { L"Electric piano: chord",    4, 50, 2, {{72,  95,   0, 450}, {76,  95,   0, 450}} },
    { L"Steel drum",             114, 30, 1, {{79, 110,   0, 350}} },
    { L"Pizzicato strings",       45, 40, 1, {{72, 110,   0, 250}} },
    { L"Wood block",           DRUMS, 20, 1, {{76, 110,   0, 100}} },
    { L"Claves",               DRUMS, 20, 1, {{75, 110,   0, 100}} },
    { L"Triangle",             DRUMS, 20, 1, {{81, 100,   0, 600}} },
};
#define SOUND_COUNT ((int)ARRAYSIZE(SOUNDS))
#define SOUND_BEEP_MID 1

static BYTE g_soundChannel[ARRAYSIZE(SOUNDS)];  // MIDI channel per sound

// ---- Global state ----
struct AppState {
    HWND        hwndMain;
    HHOOK       hKeyboardHook;
    NOTIFYICONDATA nid;

    // Hotkey config
    UINT        triggerVK;          // Virtual key code
    bool        needCtrl;
    bool        needAlt;
    bool        needShift;
    bool        needWin;

    // Sound config
    int         soundType;          // index into SOUNDS

    // UI state
    bool        waitingForKey;      // capturing next keypress as hotkey
    HWND        hwndStatus;         // label showing current hotkey
    HWND        hwndCombo;
    HWND        hwndBtnSet;
    HWND        hwndBtnTest;
    HWND        hwndBtnClear;
    HWND        hwndCheckCtrl;
    HWND        hwndCheckAlt;
    HWND        hwndCheckShift;
    HWND        hwndCheckWin;

    bool        enabled;
    bool        comboWasActive;

    // Language switching done by KeyBeep itself (replaces the Windows hotkey)
    bool        switchLang;         // setting: switch input language on hotkey
    HWND        hwndCheckSwitch;

    // A sound per input language (played for the language being switched to)
    bool        soundPerLang;
    HWND        hwndCheckPerLang;
    int         langCount;
    LANGID      langIds[MAX_LANGS];     // languages from the user's list, in order
    int         langSound[MAX_LANGS];   // index into SOUNDS
    HWND        hwndLangCombo[MAX_LANGS];
    HWND        hwndLangLabel[MAX_LANGS];
    HWND        hwndLangTest[MAX_LANGS];
    HWND        hwndCheckEnabled;
    HWND        hwndLblSound;
    int         clientHeight;           // client area height needed by the controls
    bool        triggerHeld;        // hotkey is down (ignore auto-repeat)
    bool        swallowUp;          // consume the matching key-up
    HKL         targetHkl;          // language the current switch must reach
    HKL         fromHkl;            // language before the switch
    HWND        targetWnd;          // foreground window at the moment of the press
    bool        verifying;          // verification timer is running
    int         verifyChecks;       // checks done so far
    int         resends;            // requests re-sent so far
    DWORD       switchTick;         // GetTickCount at the press

    // Persistent MIDI Out handle — opened once, reused for every note
    HMIDIOUT    hMidiOut;
} g;

// ---- Forward declarations ----
LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam);
void PlayConfiguredSound();
void UpdateHotkeyLabel();
void ShowTrayMenu(HWND hwnd);
void AddTrayIcon(HWND hwnd);
void RemoveTrayIcon();
void SaveSettings();
void LoadSettings();
wchar_t* VKToName(UINT vk, wchar_t* buf, int buflen);
bool IsAutoStartEnabled();
void SetAutoStart(bool enable);
bool SelfInstall();
bool SelfUninstall();
bool IsInstalledInstance();

// ---- Registry helpers ----
static const wchar_t* REG_KEY       = L"Software\\KeyBeep";
static const wchar_t* REG_RUN_KEY   = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static const wchar_t* APP_NAME      = L"KeyBeep";
static const wchar_t* INSTALL_SUBDIR = L"KeyBeep";
static const wchar_t* EXE_NAME      = L"KeyBeep.exe";

// Returns install path: %LOCALAPPDATA%\KeyBeep\KeyBeep.exe
static void GetInstallPath(wchar_t* buf, DWORD bufcch) {
    wchar_t appdata[MAX_PATH] = {};
    ExpandEnvironmentStringsW(L"%LOCALAPPDATA%", appdata, MAX_PATH);
    StringCchPrintfW(buf, bufcch, L"%s\\%s\\%s", appdata, INSTALL_SUBDIR, EXE_NAME);
}

// Returns install directory: %LOCALAPPDATA%\KeyBeep
static void GetInstallDir(wchar_t* buf, DWORD bufcch) {
    wchar_t appdata[MAX_PATH] = {};
    ExpandEnvironmentStringsW(L"%LOCALAPPDATA%", appdata, MAX_PATH);
    StringCchPrintfW(buf, bufcch, L"%s\\%s", appdata, INSTALL_SUBDIR);
}

// Checks if current exe is already in the install location
bool IsInstalledInstance() {
    wchar_t installPath[MAX_PATH] = {};
    GetInstallPath(installPath, MAX_PATH);
    wchar_t currentPath[MAX_PATH] = {};
    GetModuleFileNameW(NULL, currentPath, MAX_PATH);
    return (_wcsicmp(currentPath, installPath) == 0);
}

bool IsAutoStartEnabled() {
    HKEY hk;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_RUN_KEY, 0, KEY_READ, &hk) != ERROR_SUCCESS)
        return false;
    wchar_t val[MAX_PATH] = {};
    DWORD sz = sizeof(val);
    LONG res = RegQueryValueExW(hk, APP_NAME, NULL, NULL, (BYTE*)val, &sz);
    RegCloseKey(hk);
    return (res == ERROR_SUCCESS && val[0] != 0);
}

void SetAutoStart(bool enable) {
    HKEY hk;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_RUN_KEY, 0, KEY_WRITE, &hk) != ERROR_SUCCESS)
        return;
    if (enable) {
        wchar_t installPath[MAX_PATH] = {};
        GetInstallPath(installPath, MAX_PATH);
        // Wrap in quotes for paths with spaces
        wchar_t quoted[MAX_PATH + 4] = {};
        StringCchPrintfW(quoted, MAX_PATH + 4, L"\"%s\"", installPath);
        RegSetValueExW(hk, APP_NAME, 0, REG_SZ,
            (BYTE*)quoted, (DWORD)((wcslen(quoted) + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(hk, APP_NAME);
    }
    RegCloseKey(hk);
}

// Copy exe to %LOCALAPPDATA%\KeyBeep\ and add autostart
bool SelfInstall() {
    wchar_t installDir[MAX_PATH]  = {};
    wchar_t installPath[MAX_PATH] = {};
    GetInstallDir(installDir, MAX_PATH);
    GetInstallPath(installPath, MAX_PATH);

    // Create directory
    if (!CreateDirectoryW(installDir, NULL)) {
        if (GetLastError() != ERROR_ALREADY_EXISTS) {
            MessageBoxW(NULL, L"Failed to create installation directory.",
                APP_NAME, MB_ICONERROR);
            return false;
        }
    }

    // Copy current exe to install path
    wchar_t currentPath[MAX_PATH] = {};
    GetModuleFileNameW(NULL, currentPath, MAX_PATH);

    if (_wcsicmp(currentPath, installPath) != 0) {
        if (!CopyFileW(currentPath, installPath, FALSE)) {
            MessageBoxW(NULL, L"Failed to copy file.\nTry running as administrator.",
                APP_NAME, MB_ICONERROR);
            return false;
        }
    }

    SetAutoStart(true);
    return true;
}

// Remove autostart entry and delete installed files
bool SelfUninstall() {
    SetAutoStart(false);

    wchar_t installPath[MAX_PATH] = {};
    wchar_t installDir[MAX_PATH]  = {};
    GetInstallPath(installPath, MAX_PATH);
    GetInstallDir(installDir, MAX_PATH);

    // Schedule file deletion after exit (can't delete running exe directly)
    // Use cmd /c ping as delay trick — pure WinAPI, no external tools needed
    wchar_t currentPath[MAX_PATH] = {};
    GetModuleFileNameW(NULL, currentPath, MAX_PATH);

    if (_wcsicmp(currentPath, installPath) == 0) {
        // Running from install dir: schedule self-deletion via cmd
        wchar_t cmd[1024] = {};
        StringCchPrintfW(cmd, 1024,
            L"cmd.exe /c ping 127.0.0.1 -n 2 >nul & del /f /q \"%s\" & rd /s /q \"%s\"",
            installPath, installDir);
        STARTUPINFOW si = { sizeof(si) };
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi = {};
        CreateProcessW(NULL, cmd, NULL, NULL, FALSE,
            CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
        if (pi.hProcess) CloseHandle(pi.hProcess);
        if (pi.hThread)  CloseHandle(pi.hThread);
    } else {
        // Not running from install dir — just delete the installed copy
        DeleteFileW(installPath);
        RemoveDirectoryW(installDir);
    }
    return true;
}

// Default sound per language position: rising marimba, then the falling
// vibraphone "ding-dong", so the first two languages sound clearly different.
static const int LANG_DEFAULT_SOUNDS[MAX_LANGS] = { 10, 8, 4, 11, 5, 12, 6, 14 };

// Fills g.langIds from the user's language list (one entry per language)
static void InitLangList() {
    HKL list[32];
    int n = GetKeyboardLayoutList(32, list);
    g.langCount = 0;
    for (int i = 0; i < n && g.langCount < MAX_LANGS; i++) {
        LANGID id = LOWORD((UINT_PTR)list[i]);
        bool dup = false;
        for (int j = 0; j < g.langCount; j++)
            if (g.langIds[j] == id) dup = true;
        if (dup) continue;
        g.langIds[g.langCount]   = id;
        g.langSound[g.langCount] = LANG_DEFAULT_SOUNDS[g.langCount];
        g.langCount++;
    }
}

static void LangSoundValueName(LANGID id, wchar_t* buf, int cch) {
    StringCchPrintfW(buf, cch, L"LangSound_%04X", id);
}

void SaveSettings() {
    HKEY hk;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, REG_KEY, 0, NULL,
        REG_OPTION_NON_VOLATILE, KEY_WRITE, NULL, &hk, NULL) == ERROR_SUCCESS) {
        DWORD val;
        val = g.triggerVK;    RegSetValueExW(hk, L"VK",      0, REG_DWORD, (BYTE*)&val, sizeof(val));
        val = g.needCtrl;     RegSetValueExW(hk, L"Ctrl",    0, REG_DWORD, (BYTE*)&val, sizeof(val));
        val = g.needAlt;      RegSetValueExW(hk, L"Alt",     0, REG_DWORD, (BYTE*)&val, sizeof(val));
        val = g.needShift;    RegSetValueExW(hk, L"Shift",   0, REG_DWORD, (BYTE*)&val, sizeof(val));
        val = g.needWin;      RegSetValueExW(hk, L"Win",     0, REG_DWORD, (BYTE*)&val, sizeof(val));
        val = (DWORD)g.soundType; RegSetValueExW(hk, L"Sound", 0, REG_DWORD, (BYTE*)&val, sizeof(val));
        val = g.enabled;      RegSetValueExW(hk, L"Enabled", 0, REG_DWORD, (BYTE*)&val, sizeof(val));
        val = g.switchLang;   RegSetValueExW(hk, L"SwitchLang", 0, REG_DWORD, (BYTE*)&val, sizeof(val));
        val = g.soundPerLang; RegSetValueExW(hk, L"SoundPerLang", 0, REG_DWORD, (BYTE*)&val, sizeof(val));
        for (int i = 0; i < g.langCount; i++) {
            wchar_t name[32];
            LangSoundValueName(g.langIds[i], name, 32);
            val = (DWORD)g.langSound[i];
            RegSetValueExW(hk, name, 0, REG_DWORD, (BYTE*)&val, sizeof(val));
        }
        RegCloseKey(hk);
    }
}

void LoadSettings() {
    InitLangList();
    HKEY hk;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, REG_KEY, 0, KEY_READ, &hk) == ERROR_SUCCESS) {
        DWORD val, sz = sizeof(DWORD);
        if (RegQueryValueExW(hk, L"VK",      NULL, NULL, (BYTE*)&val, &sz) == ERROR_SUCCESS) g.triggerVK  = val;
        sz = sizeof(DWORD);
        if (RegQueryValueExW(hk, L"Ctrl",    NULL, NULL, (BYTE*)&val, &sz) == ERROR_SUCCESS) g.needCtrl   = !!val;
        sz = sizeof(DWORD);
        if (RegQueryValueExW(hk, L"Alt",     NULL, NULL, (BYTE*)&val, &sz) == ERROR_SUCCESS) g.needAlt    = !!val;
        sz = sizeof(DWORD);
        if (RegQueryValueExW(hk, L"Shift",   NULL, NULL, (BYTE*)&val, &sz) == ERROR_SUCCESS) g.needShift  = !!val;
        sz = sizeof(DWORD);
        if (RegQueryValueExW(hk, L"Win",     NULL, NULL, (BYTE*)&val, &sz) == ERROR_SUCCESS) g.needWin    = !!val;
        sz = sizeof(DWORD);
        if (RegQueryValueExW(hk, L"Sound",   NULL, NULL, (BYTE*)&val, &sz) == ERROR_SUCCESS && val < (DWORD)SOUND_COUNT) g.soundType = (int)val;
        sz = sizeof(DWORD);
        if (RegQueryValueExW(hk, L"Enabled", NULL, NULL, (BYTE*)&val, &sz) == ERROR_SUCCESS) g.enabled    = !!val;
        sz = sizeof(DWORD);
        if (RegQueryValueExW(hk, L"SwitchLang", NULL, NULL, (BYTE*)&val, &sz) == ERROR_SUCCESS) g.switchLang = !!val;
        sz = sizeof(DWORD);
        if (RegQueryValueExW(hk, L"SoundPerLang", NULL, NULL, (BYTE*)&val, &sz) == ERROR_SUCCESS) g.soundPerLang = !!val;
        for (int i = 0; i < g.langCount; i++) {
            wchar_t name[32];
            LangSoundValueName(g.langIds[i], name, 32);
            sz = sizeof(DWORD);
            if (RegQueryValueExW(hk, name, NULL, NULL, (BYTE*)&val, &sz) == ERROR_SUCCESS && val < (DWORD)SOUND_COUNT)
                g.langSound[i] = (int)val;
        }
        RegCloseKey(hk);
    }
}

// ---- MIDI Out init/cleanup ----
static void InitMidiOut() {
    if (g.hMidiOut) return;
    // Try MIDI_MAPPER first, then device 0 — same strategy as PiobMasterPro
    if (midiOutOpen(&g.hMidiOut, MIDI_MAPPER, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR) {
        g.hMidiOut = NULL;
        if (midiOutOpen(&g.hMidiOut, 0, 0, 0, CALLBACK_NULL) != MMSYSERR_NOERROR)
            g.hMidiOut = NULL;
    }
    if (!g.hMidiOut) return;

    // Give every distinct instrument its own channel (skipping the drum channel 9)
    // and set it up once: Program Change, CC#7 volume max, CC#91 reverb.
    BYTE chProgram[16];
    bool chUsed[16] = {};
    int nextCh = 0;
    for (int i = 0; i < SOUND_COUNT; i++) {
        const SoundDef& s = SOUNDS[i];
        int ch = -1;
        if (s.program == DRUMS) {
            ch = 9;
        } else {
            for (int c = 0; c < 16 && ch < 0; c++)
                if (chUsed[c] && c != 9 && chProgram[c] == s.program) ch = c;
            if (ch < 0) {
                if (nextCh == 9) nextCh++;
                ch = (nextCh < 16) ? nextCh++ : 0;  // more than 15 instruments: share ch 0
            }
        }
        g_soundChannel[i] = (BYTE)ch;
        if (chUsed[ch]) continue;
        chUsed[ch] = true;
        chProgram[ch] = s.program;
        if (s.program != DRUMS)
            midiOutShortMsg(g.hMidiOut, (DWORD)(0xC0 | ch) | ((DWORD)s.program << 8));
        midiOutShortMsg(g.hMidiOut, (DWORD)(0xB0 | ch) | (7UL  << 8) | (127UL << 16));
        midiOutShortMsg(g.hMidiOut, (DWORD)(0xB0 | ch) | (91UL << 8) | ((DWORD)s.reverb << 16));
    }
}

static void CloseMidiOut() {
    if (!g.hMidiOut) return;
    // All notes/sound off on every channel before closing
    for (DWORD ch = 0; ch < 16; ch++) {
        midiOutShortMsg(g.hMidiOut, (0xB0 | ch) | (120 << 8)); // All Sound Off
        midiOutShortMsg(g.hMidiOut, (0xB0 | ch) | (123 << 8)); // All Notes Off
    }
    midiOutClose(g.hMidiOut);
    g.hMidiOut = NULL;
}

// ---- Sound player (persistent MIDI Out handle) ----
// Key insight from PiobMasterPro: open HMIDIOUT ONCE at startup and reuse.
// Opening/closing per note causes failures after any system audio event.

// Plays one SoundDef: turns its notes into Note On / Note Off events sorted by
// time and sends them on the sound's channel. Runs on its own thread.
static DWORD WINAPI SoundThreadProc(LPVOID param) {
    int idx = (int)(DWORD_PTR)param;
    if (!g.hMidiOut || idx < 0 || idx >= SOUND_COUNT) return 0;
    const SoundDef& s = SOUNDS[idx];
    DWORD ch = g_soundChannel[idx];

    struct Ev { DWORD t; bool on; BYTE key; BYTE vel; } ev[8];
    int n = 0;
    for (int i = 0; i < s.noteCount && i < 4; i++) {
        const SoundNote& nt = s.notes[i];
        ev[n++] = { nt.startMs,             true,  nt.key, nt.vel };
        ev[n++] = { (DWORD)nt.startMs + nt.lenMs, false, nt.key, 64 };
    }
    // Insertion sort by time; at the same time Note Off goes first
    for (int i = 1; i < n; i++) {
        Ev e = ev[i];
        int j = i - 1;
        while (j >= 0 && (ev[j].t > e.t || (ev[j].t == e.t && ev[j].on && !e.on))) {
            ev[j + 1] = ev[j];
            j--;
        }
        ev[j + 1] = e;
    }

    DWORD now = 0;
    for (int i = 0; i < n; i++) {
        if (ev[i].t > now) { Sleep(ev[i].t - now); now = ev[i].t; }
        DWORD status = (ev[i].on ? 0x90 : 0x80) | ch;
        midiOutShortMsg(g.hMidiOut, status | ((DWORD)ev[i].key << 8) | ((DWORD)ev[i].vel << 16));
    }
    return 0;
}

static void PlaySoundIndex(int idx) {
    HANDLE hThread = CreateThread(NULL, 0, SoundThreadProc, (LPVOID)(DWORD_PTR)idx, 0, NULL);
    if (hThread) CloseHandle(hThread);
}

void PlayConfiguredSound() {
    PlaySoundIndex(g.soundType);
}

// ---- VK name helper ----
// Returns true if vk is a modifier key (Ctrl/Alt/Shift/Win)
static bool IsModifierVK(UINT vk) {
    return vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
           vk == VK_MENU    || vk == VK_LMENU    || vk == VK_RMENU    ||
           vk == VK_SHIFT   || vk == VK_LSHIFT   || vk == VK_RSHIFT   ||
           vk == VK_LWIN    || vk == VK_RWIN;
}
// Returns true if vk belongs to Ctrl group
static bool IsCtrlVK(UINT vk)  { return vk==VK_CONTROL||vk==VK_LCONTROL||vk==VK_RCONTROL; }
// Returns true if vk belongs to Alt group
static bool IsAltVK(UINT vk)   { return vk==VK_MENU||vk==VK_LMENU||vk==VK_RMENU; }
// Returns true if vk belongs to Shift group
static bool IsShiftVK(UINT vk) { return vk==VK_SHIFT||vk==VK_LSHIFT||vk==VK_RSHIFT; }
// Returns true if vk belongs to Win group
static bool IsWinVK(UINT vk)   { return vk==VK_LWIN||vk==VK_RWIN; }

wchar_t* VKToName(UINT vk, wchar_t* buf, int buflen) {
    if (vk == 0) { StringCchCopyW(buf, buflen, L"(not set)"); return buf; }
    UINT sc = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    // Mark extended keys so GetKeyNameTextW returns distinct names
    if (vk == VK_LEFT   || vk == VK_RIGHT  || vk == VK_UP    || vk == VK_DOWN   ||
        vk == VK_INSERT || vk == VK_DELETE || vk == VK_HOME  || vk == VK_END    ||
        vk == VK_PRIOR  || vk == VK_NEXT   || vk == VK_NUMLOCK ||
        vk == VK_RCONTROL || vk == VK_RMENU || vk == VK_RSHIFT ||
        vk == VK_DIVIDE || vk == VK_LWIN   || vk == VK_RWIN)
        sc |= 0x100;
    LONG lParam = sc << 16;
    if (!GetKeyNameTextW(lParam, buf, buflen) || buf[0] == 0) {
        StringCchPrintfW(buf, buflen, L"VK 0x%02X", vk);
    }
    return buf;
}

static bool IsComboActive() {
    if (g.triggerVK == 0) return false;

    bool ctrl  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
    bool alt   = (GetAsyncKeyState(VK_MENU)    & 0x8000) != 0;
    bool shift = (GetAsyncKeyState(VK_SHIFT)   & 0x8000) != 0;
    bool win   = ((GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000) != 0;
    bool main  = (GetAsyncKeyState(g.triggerVK) & 0x8000) != 0;

    return main &&
           ctrl == g.needCtrl &&
           alt == g.needAlt &&
           shift == g.needShift &&
           win == g.needWin;
}

// ---- Update hotkey label ----
void UpdateHotkeyLabel() {
    if (!g.hwndStatus) return;
    wchar_t keyName[64] = {};
    VKToName(g.triggerVK, keyName, 64);

    wchar_t label[256] = {};
    if (g.triggerVK == 0) {
        StringCchCopyW(label, 256, L"Click [Set Key] and press the desired key");
    } else {
        wchar_t combo[128] = {};
        if (g.needCtrl)  StringCchCatW(combo, 128, L"Ctrl+");
        if (g.needAlt)   StringCchCatW(combo, 128, L"Alt+");
        if (g.needShift) StringCchCatW(combo, 128, L"Shift+");
        if (g.needWin)   StringCchCatW(combo, 128, L"Win+");
        StringCchCatW(combo, 128, keyName);
        StringCchPrintfW(label, 256, L"Hotkey: %s", combo);
    }
    SetWindowTextW(g.hwndStatus, label);
}

// ---- Input language switching ----
// The Windows language hotkey fires on key release and is cancelled when another
// key goes down while it is held, so a fast "` + letter" roll-over loses the
// switch while KeyBeep still beeps. In this mode KeyBeep swallows the hotkey,
// asks the focused window for an explicit layout (an absolute request, so
// re-sending it is harmless), then checks that the layout really changed and
// re-sends the request while it has not.

static void GetSwitchLogPath(wchar_t* buf, DWORD cch) {
    wchar_t dir[MAX_PATH] = {};
    GetInstallDir(dir, MAX_PATH);
    CreateDirectoryW(dir, NULL);
    StringCchPrintfW(buf, cch, L"%s\\switch_log.txt", dir);
}

static void LangName(HKL hkl, wchar_t* buf, int cch) {
    LANGID lid = LOWORD((UINT_PTR)hkl);
    if (!GetLocaleInfoW(MAKELCID(lid, SORT_DEFAULT), LOCALE_SISO639LANGNAME, buf, cch))
        StringCchPrintfW(buf, cch, L"%04X", lid);
}

static void WindowProcessName(HWND hwnd, wchar_t* buf, DWORD cch) {
    buf[0] = 0;
    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (h) {
        wchar_t path[MAX_PATH] = {};
        DWORD n = MAX_PATH;
        if (QueryFullProcessImageNameW(h, 0, path, &n)) {
            const wchar_t* s = wcsrchr(path, L'\\');
            StringCchCopyW(buf, cch, s ? s + 1 : path);
        }
        CloseHandle(h);
    }
    if (!buf[0]) StringCchCopyW(buf, cch, L"?");
}

// Appends one line to %LOCALAPPDATA%\KeyBeep\switch_log.txt (rotated at 512 KB)
static void LogSwitch(const wchar_t* result) {
    wchar_t path[MAX_PATH] = {};
    GetSwitchLogPath(path, MAX_PATH);

    WIN32_FILE_ATTRIBUTE_DATA fad;
    if (GetFileAttributesExW(path, GetFileExInfoStandard, &fad) && fad.nFileSizeLow > 512 * 1024) {
        wchar_t old[MAX_PATH] = {};
        StringCchPrintfW(old, MAX_PATH, L"%s.old", path);
        MoveFileExW(path, old, MOVEFILE_REPLACE_EXISTING);
    }

    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t from[16], to[16], proc[MAX_PATH];
    LangName(g.fromHkl, from, 16);
    LangName(g.targetHkl, to, 16);
    WindowProcessName(g.targetWnd, proc, MAX_PATH);

    wchar_t line[512] = {};
    StringCchPrintfW(line, 512,
        L"%04u-%02u-%02u %02u:%02u:%02u.%03u  %s -> %s  %-13s %4lums  resends=%d  %s\r\n",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds,
        from, to, result, GetTickCount() - g.switchTick, g.resends, proc);

    char utf8[1024] = {};
    int len = WideCharToMultiByte(CP_UTF8, 0, line, -1, utf8, sizeof(utf8), NULL, NULL);
    HANDLE hf = CreateFileW(path, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE,
        NULL, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hf != INVALID_HANDLE_VALUE) {
        DWORD written = 0;
        if (len > 1) WriteFile(hf, utf8, (DWORD)(len - 1), &written, NULL);
        CloseHandle(hf);
    }
}

// The window that receives the keystrokes: the focused child of the foreground window
static HWND GetFocusTarget(HWND fg) {
    DWORD tid = GetWindowThreadProcessId(fg, NULL);
    GUITHREADINFO gti = { sizeof(gti) };
    if (tid && GetGUIThreadInfo(tid, &gti) && gti.hwndFocus) return gti.hwndFocus;
    return fg;
}

static HKL GetWindowLayout(HWND hwnd) {
    return GetKeyboardLayout(GetWindowThreadProcessId(hwnd, NULL));
}

// The layout after 'cur' in the user's language list (wraps around)
static HKL NextLayout(HKL cur) {
    HKL list[32];
    int n = GetKeyboardLayoutList(32, list);
    if (n <= 0) return cur;
    int idx = -1;
    for (int i = 0; i < n && idx < 0; i++)
        if (list[i] == cur) idx = i;
    for (int i = 0; i < n && idx < 0; i++)
        if (LOWORD((UINT_PTR)list[i]) == LOWORD((UINT_PTR)cur)) idx = i;
    return list[(idx + 1) % n];
}

static void SendLangRequest(HWND fg, HKL hkl) {
    HWND focus = GetFocusTarget(fg);
    PostMessageW(focus, WM_INPUTLANGCHANGEREQUEST, 0, (LPARAM)hkl);
    if (focus != fg) PostMessageW(fg, WM_INPUTLANGCHANGEREQUEST, 0, (LPARAM)hkl);
}

static void FinishVerify(const wchar_t* result) {
    KillTimer(g.hwndMain, TIMER_VERIFY_LANG);
    g.verifying = false;
    LogSwitch(result);
}

// Sound for the language of 'hkl'; the main sound for a language not in the list
static int SoundForLayout(HKL hkl) {
    LANGID id = LOWORD((UINT_PTR)hkl);
    for (int i = 0; i < g.langCount; i++)
        if (g.langIds[i] == id) return g.langSound[i];
    return g.soundType;
}

// When Windows does the switch: the layout it should switch to (a guess)
static HKL PredictNextLayout() {
    HWND fg = GetForegroundWindow();
    if (!fg) return NULL;
    return NextLayout(GetWindowLayout(GetFocusTarget(fg)));
}

// Called from the keyboard hook (main thread) on the first key-down of the hotkey.
// Returns the layout it switches to, or NULL when there is no foreground window.
static HKL StartLanguageSwitch() {
    HWND fg = GetForegroundWindow();
    if (!fg) return NULL;
    HKL cur = GetWindowLayout(GetFocusTarget(fg));
    // A second press before the first switch landed counts from the pending
    // target, so two quick presses always mean "switch twice".
    HKL base = (g.verifying && fg == g.targetWnd) ? g.targetHkl : cur;
    if (g.verifying) FinishVerify(L"SUPERSEDED");

    g.fromHkl      = base;
    g.targetHkl    = NextLayout(base);
    g.targetWnd    = fg;
    g.switchTick   = GetTickCount();
    g.verifyChecks = 0;
    g.resends      = 0;
    g.verifying    = true;

    SendLangRequest(fg, g.targetHkl);
    SetTimer(g.hwndMain, TIMER_VERIFY_LANG, VERIFY_INTERVAL_MS, NULL);
    return g.targetHkl;
}

static void VerifyLanguageSwitch() {
    if (!g.verifying) { KillTimer(g.hwndMain, TIMER_VERIFY_LANG); return; }
    g.verifyChecks++;

    HWND fg = GetForegroundWindow();
    if (fg != g.targetWnd) { FinishVerify(L"FOCUS-CHANGED"); return; }

    if (GetWindowLayout(GetFocusTarget(fg)) == g.targetHkl) {
        FinishVerify(g.resends ? L"OK-AFTER-RETRY" : L"OK");
        return;
    }
    if (g.verifyChecks >= VERIFY_MAX_CHECKS) { FinishVerify(L"FAILED"); return; }

    // Give the first request one interval, then re-send on every check
    if (g.verifyChecks >= 2) {
        SendLangRequest(fg, g.targetHkl);
        g.resends++;
    }
}

// ---- Low-level keyboard hook ----
LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION) {
        KBDLLHOOKSTRUCT* kb = (KBDLLHOOKSTRUCT*)lParam;

        if (g.waitingForKey) {
            // Capture mode: accept ANY key including standalone modifiers (Ctrl, Alt, Shift, Win)
            if (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN) {
                UINT vk = kb->vkCode;

                // Ignore modifier keys while the user is choosing the main key.
                // This prevents Ctrl/Alt/Shift/Win from being captured as the hotkey itself.
                if (IsModifierVK(vk)) {
                    return CallNextHookEx(g.hKeyboardHook, nCode, wParam, lParam);
                }

                g.waitingForKey = false;
                g.triggerVK = vk;

                // Read current modifier state at the moment the main key is pressed.
                bool rawCtrl  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
                bool rawAlt   = (GetAsyncKeyState(VK_MENU)    & 0x8000) != 0;
                bool rawShift = (GetAsyncKeyState(VK_SHIFT)   & 0x8000) != 0;
                bool rawWin   = ((GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000) != 0;

                g.needCtrl  = rawCtrl;
                g.needAlt   = rawAlt;
                g.needShift = rawShift;
                g.needWin   = rawWin;

                // Sync checkboxes
                SendMessageW(g.hwndCheckCtrl,  BM_SETCHECK, g.needCtrl  ? BST_CHECKED : BST_UNCHECKED, 0);
                SendMessageW(g.hwndCheckAlt,   BM_SETCHECK, g.needAlt   ? BST_CHECKED : BST_UNCHECKED, 0);
                SendMessageW(g.hwndCheckShift, BM_SETCHECK, g.needShift ? BST_CHECKED : BST_UNCHECKED, 0);
                SendMessageW(g.hwndCheckWin,   BM_SETCHECK, g.needWin   ? BST_CHECKED : BST_UNCHECKED, 0);

                UpdateHotkeyLabel();
                SetWindowTextW(g.hwndBtnSet, L"Set Key");
                KillTimer(g.hwndMain, TIMER_WAITING_KEY);
                SaveSettings();
                return 1; // consume the key
            }
            return CallNextHookEx(g.hKeyboardHook, nCode, wParam, lParam);
        }

        if (g.triggerVK != 0 && kb->vkCode == g.triggerVK) {
            bool down = (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN);
            if (down) {
                bool ctrl  = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
                bool alt   = (GetAsyncKeyState(VK_MENU)    & 0x8000) != 0;
                bool shift = (GetAsyncKeyState(VK_SHIFT)   & 0x8000) != 0;
                bool win   = ((GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000) != 0;

                if (ctrl == g.needCtrl && alt == g.needAlt &&
                    shift == g.needShift && win == g.needWin)
                {
                    // Act once per physical press; auto-repeat only gets swallowed
                    if (!g.triggerHeld) {
                        g.triggerHeld = true;
                        HKL target = NULL;
                        if (g.switchLang)        target = StartLanguageSwitch();
                        else if (g.soundPerLang) target = PredictNextLayout();
                        if (g.enabled) {
                            int snd = (g.soundPerLang && target) ? SoundForLayout(target) : g.soundType;
                            PostMessageW(g.hwndMain, WM_USER + 10, (WPARAM)snd, 0);
                        }
                    }
                    if (g.switchLang) {
                        // Swallow it: Windows must not run its own (second) switch
                        g.swallowUp = true;
                        return 1;
                    }
                }
            } else {
                g.triggerHeld = false;
                if (g.swallowUp) {
                    g.swallowUp = false;
                    return 1;
                }
            }
        }

        if (!g.waitingForKey && (wParam == WM_KEYUP || wParam == WM_SYSKEYUP))
        {
            if (!IsComboActive()) g.comboWasActive = false;
        }
    }
    return CallNextHookEx(g.hKeyboardHook, nCode, wParam, lParam);
}

// ---- Tray icon ----
void AddTrayIcon(HWND hwnd) {
    ZeroMemory(&g.nid, sizeof(g.nid));
    g.nid.cbSize           = sizeof(NOTIFYICONDATA);
    g.nid.hWnd             = hwnd;
    g.nid.uID              = IDI_TRAY;
    g.nid.uFlags           = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g.nid.uCallbackMessage = WM_TRAYICON;
    g.nid.hIcon            = LoadIconW(GetModuleHandleW(NULL), MAKEINTRESOURCEW(IDI_MAIN));
    if (!g.nid.hIcon) g.nid.hIcon = LoadIconW(NULL, IDI_APPLICATION);
    StringCchCopyW(g.nid.szTip, ARRAYSIZE(g.nid.szTip), L"KeyBeep");
    Shell_NotifyIconW(NIM_ADD, &g.nid);
}

void RemoveTrayIcon() {
    Shell_NotifyIconW(NIM_DELETE, &g.nid);
}

void ShowTrayMenu(HWND hwnd) {
    POINT pt;
    GetCursorPos(&pt);
    HMENU hMenu = CreatePopupMenu();
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_SHOW, L"Open Settings");
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_OPENLOG, L"Open language switch log");
    AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);

    bool autoStartOn = IsAutoStartEnabled();
    bool isInstalled = IsInstalledInstance();

    // Autostart toggle (only meaningful if installed)
    UINT autoFlags = MF_STRING | (autoStartOn ? MF_CHECKED : MF_UNCHECKED);
    if (!isInstalled) autoFlags |= MF_GRAYED;
    AppendMenuW(hMenu, autoFlags, ID_TRAY_AUTOSTART,
        autoStartOn ? L"Autostart: Enabled" : L"Autostart: Disabled");

    AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);

    if (!isInstalled) {
        AppendMenuW(hMenu, MF_STRING, ID_TRAY_INSTALL,
            L"Install (add to autostart)");
    } else {
        AppendMenuW(hMenu, MF_STRING | MF_GRAYED, ID_TRAY_INSTALL, L"Already installed");
        AppendMenuW(hMenu, MF_STRING, ID_TRAY_UNINSTALL, L"Uninstall");
    }

    AppendMenuW(hMenu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(hMenu, MF_STRING, ID_TRAY_EXIT, L"Exit");
    SetForegroundWindow(hwnd);
    TrackPopupMenu(hMenu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, hwnd, NULL);
    DestroyMenu(hMenu);
}

// Enables only the sound controls that matter: none while the sound is off,
// otherwise either the single sound or the per-language rows.
static void UpdateSoundControls() {
    bool single  = g.enabled && !g.soundPerLang;
    bool perLang = g.enabled && g.soundPerLang;
    EnableWindow(g.hwndLblSound,     single);
    EnableWindow(g.hwndCombo,        single);
    EnableWindow(g.hwndBtnTest,      single);
    EnableWindow(g.hwndCheckPerLang, g.enabled);
    for (int i = 0; i < g.langCount; i++) {
        EnableWindow(g.hwndLangLabel[i], perLang);
        EnableWindow(g.hwndLangCombo[i], perLang);
        EnableWindow(g.hwndLangTest[i],  perLang);
    }
}

// ---- Create main window UI ----
void CreateControls(HWND hwnd) {
    HFONT hFont = (HFONT)GetStockObject(DEFAULT_GUI_FONT);

    // Title
    HWND lbl = CreateWindowExW(0, L"STATIC", L"KeyBeep - keyboard press sound",
        WS_CHILD | WS_VISIBLE | SS_CENTER,
        10, 10, 360, 20, hwnd, NULL, NULL, NULL);
    SendMessageW(lbl, WM_SETFONT, (WPARAM)hFont, TRUE);

    // Current hotkey display
    g.hwndStatus = CreateWindowExW(WS_EX_CLIENTEDGE, L"STATIC", L"",
        WS_CHILD | WS_VISIBLE | SS_CENTER,
        10, 40, 360, 24, hwnd, (HMENU)ID_STATIC_HOTKEY, NULL, NULL);
    SendMessageW(g.hwndStatus, WM_SETFONT, (WPARAM)hFont, TRUE);

    // Modifier checkboxes
    HWND lbl2 = CreateWindowExW(0, L"STATIC", L"Modifiers (optional):",
        WS_CHILD | WS_VISIBLE,
        10, 76, 180, 18, hwnd, NULL, NULL, NULL);
    SendMessageW(lbl2, WM_SETFONT, (WPARAM)hFont, TRUE);

    g.hwndCheckCtrl = CreateWindowExW(0, L"BUTTON", L"Ctrl",
        WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        10, 96, 70, 20, hwnd, (HMENU)ID_CHECK_CTRL, NULL, NULL);
    SendMessageW(g.hwndCheckCtrl, WM_SETFONT, (WPARAM)hFont, TRUE);

    g.hwndCheckAlt = CreateWindowExW(0, L"BUTTON", L"Alt",
        WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        85, 96, 70, 20, hwnd, (HMENU)ID_CHECK_ALT, NULL, NULL);
    SendMessageW(g.hwndCheckAlt, WM_SETFONT, (WPARAM)hFont, TRUE);

    g.hwndCheckShift = CreateWindowExW(0, L"BUTTON", L"Shift",
        WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        160, 96, 70, 20, hwnd, (HMENU)ID_CHECK_SHIFT, NULL, NULL);
    SendMessageW(g.hwndCheckShift, WM_SETFONT, (WPARAM)hFont, TRUE);

    g.hwndCheckWin = CreateWindowExW(0, L"BUTTON", L"Win",
        WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        235, 96, 70, 20, hwnd, (HMENU)ID_CHECK_WIN, NULL, NULL);
    SendMessageW(g.hwndCheckWin, WM_SETFONT, (WPARAM)hFont, TRUE);

    // Buttons: Set key, Clear
    g.hwndBtnSet = CreateWindowExW(0, L"BUTTON", L"Set Key",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        10, 126, 170, 28, hwnd, (HMENU)ID_BTN_SET_KEY, NULL, NULL);
    SendMessageW(g.hwndBtnSet, WM_SETFONT, (WPARAM)hFont, TRUE);

    g.hwndBtnClear = CreateWindowExW(0, L"BUTTON", L"Clear",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        190, 126, 90, 28, hwnd, (HMENU)ID_BTN_CLEAR, NULL, NULL);
    SendMessageW(g.hwndBtnClear, WM_SETFONT, (WPARAM)hFont, TRUE);

    // Language switch checkbox (not part of the sound settings)
    g.hwndCheckSwitch = CreateWindowExW(0, L"BUTTON",
        L"Switch input language myself (and verify it switched)",
        WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        10, 164, 360, 20, hwnd, (HMENU)ID_CHECK_SWITCH, NULL, NULL);
    SendMessageW(g.hwndCheckSwitch, WM_SETFONT, (WPARAM)hFont, TRUE);
    SendMessageW(g.hwndCheckSwitch, BM_SETCHECK, g.switchLang ? BST_CHECKED : BST_UNCHECKED, 0);

    CreateWindowExW(0, L"STATIC", NULL,
        WS_CHILD | WS_VISIBLE | SS_ETCHEDHORZ,
        10, 192, 360, 2, hwnd, NULL, NULL, NULL);

    // ---- Sound group. The master switch comes first, then two exclusive modes:
    // one sound for every switch, or a sound per language. UpdateSoundControls()
    // enables only the controls of the active mode.
    g.hwndCheckEnabled = CreateWindowExW(0, L"BUTTON", L"Play a sound on the hotkey",
        WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        10, 202, 360, 20, hwnd, (HMENU)5001, NULL, NULL);
    SendMessageW(g.hwndCheckEnabled, WM_SETFONT, (WPARAM)hFont, TRUE);
    SendMessageW(g.hwndCheckEnabled, BM_SETCHECK, g.enabled ? BST_CHECKED : BST_UNCHECKED, 0);

    // Mode 1: one sound
    int y = 230;
    g.hwndLblSound = CreateWindowExW(0, L"STATIC", L"Sound type:",
        WS_CHILD | WS_VISIBLE,
        30, y + 4, 95, 18, hwnd, NULL, NULL, NULL);
    SendMessageW(g.hwndLblSound, WM_SETFONT, (WPARAM)hFont, TRUE);

    g.hwndCombo = CreateWindowExW(0, L"COMBOBOX", NULL,
        WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
        130, y, 160, 360, hwnd, (HMENU)ID_COMBO_SOUND, NULL, NULL);
    SendMessageW(g.hwndCombo, WM_SETFONT, (WPARAM)hFont, TRUE);
    for (int i = 0; i < SOUND_COUNT; i++)
        SendMessageW(g.hwndCombo, CB_ADDSTRING, 0, (LPARAM)SOUNDS[i].name);
    SendMessageW(g.hwndCombo, CB_SETCURSEL, (WPARAM)g.soundType, 0);

    g.hwndBtnTest = CreateWindowExW(0, L"BUTTON", L"Test",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        296, y - 1, 74, 24, hwnd, (HMENU)ID_BTN_TEST, NULL, NULL);
    SendMessageW(g.hwndBtnTest, WM_SETFONT, (WPARAM)hFont, TRUE);
    y += 32;

    // Mode 2: a sound per language, one row per language in the user's list
    g.hwndCheckPerLang = CreateWindowExW(0, L"BUTTON",
        L"Different sound for each language",
        WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
        30, y, 340, 20, hwnd, (HMENU)ID_CHECK_PERLANG, NULL, NULL);
    SendMessageW(g.hwndCheckPerLang, WM_SETFONT, (WPARAM)hFont, TRUE);
    SendMessageW(g.hwndCheckPerLang, BM_SETCHECK, g.soundPerLang ? BST_CHECKED : BST_UNCHECKED, 0);
    y += 26;

    for (int i = 0; i < g.langCount; i++) {
        wchar_t langName[64] = {};
        if (!GetLocaleInfoW(MAKELCID(g.langIds[i], SORT_DEFAULT), LOCALE_SENGLISHLANGUAGENAME, langName, 64))
            StringCchPrintfW(langName, 64, L"Language %04X", g.langIds[i]);
        g.hwndLangLabel[i] = CreateWindowExW(0, L"STATIC", langName,
            WS_CHILD | WS_VISIBLE,
            48, y + 4, 80, 18, hwnd, NULL, NULL, NULL);
        SendMessageW(g.hwndLangLabel[i], WM_SETFONT, (WPARAM)hFont, TRUE);

        HWND combo = CreateWindowExW(0, L"COMBOBOX", NULL,
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
            130, y, 160, 360, hwnd, (HMENU)(INT_PTR)(ID_COMBO_LANG_BASE + i), NULL, NULL);
        SendMessageW(combo, WM_SETFONT, (WPARAM)hFont, TRUE);
        for (int s = 0; s < SOUND_COUNT; s++)
            SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)SOUNDS[s].name);
        SendMessageW(combo, CB_SETCURSEL, (WPARAM)g.langSound[i], 0);
        g.hwndLangCombo[i] = combo;

        g.hwndLangTest[i] = CreateWindowExW(0, L"BUTTON", L"Test",
            WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
            296, y - 1, 74, 24, hwnd, (HMENU)(INT_PTR)(ID_BTN_LANG_TEST_BASE + i), NULL, NULL);
        SendMessageW(g.hwndLangTest[i], WM_SETFONT, (WPARAM)hFont, TRUE);
        y += 28;
    }
    UpdateSoundControls();

    // Separator line (static)
    CreateWindowExW(0, L"STATIC", NULL,
        WS_CHILD | WS_VISIBLE | SS_ETCHEDHORZ,
        10, y + 4, 360, 2, hwnd, NULL, NULL, NULL);

    // Info label
    HWND info = CreateWindowExW(0, L"STATIC",
        L"App runs in tray. Press the assigned key to hear the sound.",
        WS_CHILD | WS_VISIBLE | SS_CENTER,
        10, y + 12, 360, 32, hwnd, NULL, NULL, NULL);
    SendMessageW(info, WM_SETFONT, (WPARAM)hFont, TRUE);
    g.clientHeight = y + 12 + 32 + 8;

    // Sync checkboxes from loaded state
    SendMessageW(g.hwndCheckCtrl,  BM_SETCHECK, g.needCtrl  ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g.hwndCheckAlt,   BM_SETCHECK, g.needAlt   ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g.hwndCheckShift, BM_SETCHECK, g.needShift ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g.hwndCheckWin,   BM_SETCHECK, g.needWin   ? BST_CHECKED : BST_UNCHECKED, 0);

    UpdateHotkeyLabel();
}

// ---- Window procedure ----
LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
    case WM_CREATE:
        g.hwndMain = hwnd;
        AddTrayIcon(hwnd);
        CreateControls(hwnd);
        InitMidiOut();
        return 0;

    case WM_USER + 10:  // play sound (posted from hook), wParam = index into SOUNDS
        PlaySoundIndex((int)wParam);
        return 0;

    case WM_COMMAND: {
        WORD id = LOWORD(wParam);
        if (HIWORD(wParam) == BN_CLICKED &&
            (id == ID_CHECK_CTRL || id == ID_CHECK_ALT ||
             id == ID_CHECK_SHIFT || id == ID_CHECK_WIN))
        {
            g.needCtrl  = (SendMessageW(g.hwndCheckCtrl,  BM_GETCHECK, 0, 0) == BST_CHECKED);
            g.needAlt   = (SendMessageW(g.hwndCheckAlt,   BM_GETCHECK, 0, 0) == BST_CHECKED);
            g.needShift = (SendMessageW(g.hwndCheckShift, BM_GETCHECK, 0, 0) == BST_CHECKED);
            g.needWin   = (SendMessageW(g.hwndCheckWin,   BM_GETCHECK, 0, 0) == BST_CHECKED);
            UpdateHotkeyLabel();
            SaveSettings();
            return 0;
        }

        if (id == ID_BTN_SET_KEY) {
            g.waitingForKey = true;
            SetWindowTextW(g.hwndBtnSet, L"Press a key...");
            // Auto-cancel after 5 seconds
            SetTimer(hwnd, TIMER_WAITING_KEY, 5000, NULL);
        }
        else if (id == ID_BTN_CLEAR) {
            g.triggerVK = 0;
            g.needCtrl = g.needAlt = g.needShift = g.needWin = false;
            SendMessageW(g.hwndCheckCtrl,  BM_SETCHECK, BST_UNCHECKED, 0);
            SendMessageW(g.hwndCheckAlt,   BM_SETCHECK, BST_UNCHECKED, 0);
            SendMessageW(g.hwndCheckShift, BM_SETCHECK, BST_UNCHECKED, 0);
            SendMessageW(g.hwndCheckWin,   BM_SETCHECK, BST_UNCHECKED, 0);
            UpdateHotkeyLabel();
            SaveSettings();
        }
        else if (id == ID_BTN_TEST) {
            PlayConfiguredSound();
        }
        else if (id == ID_COMBO_SOUND && HIWORD(wParam) == CBN_SELCHANGE) {
            int sel = (int)SendMessageW(g.hwndCombo, CB_GETCURSEL, 0, 0);
            if (sel != CB_ERR) {
                g.soundType = sel;
                PlayConfiguredSound();  // preview the chosen sound
            }
            SaveSettings();
        }
        else if (id == 5001) {  // "Play a sound on the hotkey" checkbox
            g.enabled = (SendMessageW((HWND)lParam, BM_GETCHECK, 0, 0) == BST_CHECKED);
            UpdateSoundControls();
            SaveSettings();
        }
        else if (id >= ID_BTN_LANG_TEST_BASE && id < ID_BTN_LANG_TEST_BASE + g.langCount) {
            PlaySoundIndex(g.langSound[id - ID_BTN_LANG_TEST_BASE]);
        }
        else if (id == ID_CHECK_PERLANG) {
            g.soundPerLang = (SendMessageW(g.hwndCheckPerLang, BM_GETCHECK, 0, 0) == BST_CHECKED);
            UpdateSoundControls();
            SaveSettings();
        }
        else if (id >= ID_COMBO_LANG_BASE && id < ID_COMBO_LANG_BASE + g.langCount) {
            if (HIWORD(wParam) == CBN_SELCHANGE) {
                int i   = id - ID_COMBO_LANG_BASE;
                int sel = (int)SendMessageW(g.hwndLangCombo[i], CB_GETCURSEL, 0, 0);
                if (sel != CB_ERR) {
                    g.langSound[i] = sel;
                    PlaySoundIndex(sel);    // preview
                    SaveSettings();
                }
            }
        }
        else if (id == ID_CHECK_SWITCH) {
            g.switchLang = (SendMessageW(g.hwndCheckSwitch, BM_GETCHECK, 0, 0) == BST_CHECKED);
            SaveSettings();
        }
        else if (id == ID_TRAY_OPENLOG) {
            wchar_t path[MAX_PATH] = {};
            GetSwitchLogPath(path, MAX_PATH);
            if (GetFileAttributesW(path) == INVALID_FILE_ATTRIBUTES)
                MessageBoxW(hwnd, L"No language switches logged yet.", APP_NAME, MB_ICONINFORMATION);
            else
                ShellExecuteW(hwnd, L"open", L"notepad.exe", path, NULL, SW_SHOWNORMAL);
        }
        else if (id == ID_TRAY_SHOW) {
            ShowWindow(hwnd, SW_RESTORE);
            SetForegroundWindow(hwnd);
        }
        else if (id == ID_TRAY_AUTOSTART) {
            bool cur = IsAutoStartEnabled();
            SetAutoStart(!cur);
        }
        else if (id == ID_TRAY_INSTALL) {
            if (SelfInstall()) {
                // Launch installed copy and exit current instance
                wchar_t installPath[MAX_PATH] = {};
                GetInstallPath(installPath, MAX_PATH);
                STARTUPINFOW si = { sizeof(si) };
                PROCESS_INFORMATION pi = {};
                if (CreateProcessW(installPath, NULL, NULL, NULL, FALSE,
                    0, NULL, NULL, &si, &pi)) {
                    CloseHandle(pi.hProcess);
                    CloseHandle(pi.hThread);
                }
                MessageBoxW(hwnd,
                    L"Installed successfully!\n"
                    L"Program copied to:\n"
                    L"%LOCALAPPDATA%\\KeyBeep\\KeyBeep.exe\n\n"
                    L"Added to Windows autostart.",
                    APP_NAME, MB_ICONINFORMATION);
                DestroyWindow(hwnd);
            }
        }
        else if (id == ID_TRAY_UNINSTALL) {
            int res = MessageBoxW(hwnd,
                L"Uninstall KeyBeep?\n"
                L"Files and autostart entry will be removed.",
                APP_NAME, MB_ICONQUESTION | MB_YESNO);
            if (res == IDYES) {
                SelfUninstall();
                DestroyWindow(hwnd);
            }
        }
        else if (id == ID_TRAY_EXIT) {
            DestroyWindow(hwnd);
        }
        return 0;
    }

    case WM_TIMER:
        if (wParam == TIMER_VERIFY_LANG) {
            VerifyLanguageSwitch();
            return 0;
        }
        if (wParam == TIMER_WAITING_KEY && g.waitingForKey) {
            g.waitingForKey = false;
            SetWindowTextW(g.hwndBtnSet, L"Set Key");
            KillTimer(hwnd, TIMER_WAITING_KEY);
        }
        return 0;

    case WM_TRAYICON:
        if (lParam == WM_RBUTTONUP) {
            ShowTrayMenu(hwnd);
        } else if (lParam == WM_LBUTTONDBLCLK) {
            ShowWindow(hwnd, SW_RESTORE);
            SetForegroundWindow(hwnd);
        }
        return 0;

    case WM_CLOSE:
        // Minimize to tray instead of closing
        ShowWindow(hwnd, SW_HIDE);
        return 0;

    case WM_DESTROY:
        RemoveTrayIcon();
        if (g.hKeyboardHook) UnhookWindowsHookEx(g.hKeyboardHook);
        CloseMidiOut();
        PostQuitMessage(0);
        return 0;

    default:
        return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

// ---- WinMain ----
int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, LPWSTR, int) {

    // ---- Handle /uninstall command (called from Add/Remove Programs) ----
    LPWSTR cmd = GetCommandLineW();
    if (wcsstr(cmd, L"/uninstall") || wcsstr(cmd, L"-uninstall")) {
        int r = MessageBoxW(NULL,
            L"Uninstall KeyBeep?\n\n"
            L"The program, shortcuts, and autostart entry will be removed.",
            L"Uninstall KeyBeep", MB_YESNO | MB_ICONQUESTION);
        if (r == IDYES) {
            // Terminate any running instance
            HWND hw = FindWindowW(L"KeyBeepWnd", NULL);
            if (hw) {
                DWORD pid = 0; GetWindowThreadProcessId(hw, &pid);
                HANDLE hp = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
                if (hp) { TerminateProcess(hp, 0); CloseHandle(hp); Sleep(700); }
            }
            // Remove autostart
            SetAutoStart(false);
            // Remove uninstall registry key
            RegDeleteKeyW(HKEY_CURRENT_USER,
                L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\KeyBeep");
            // Remove app settings
            RegDeleteKeyW(HKEY_CURRENT_USER, L"Software\\KeyBeep");
            // Remove Start Menu shortcut
            wchar_t path[MAX_PATH] = {}, lnk[MAX_PATH] = {};
            if (SHGetFolderPathW(NULL, CSIDL_PROGRAMS, NULL, 0, path) == S_OK) {
                StringCchPrintfW(lnk, MAX_PATH, L"%s\\KeyBeep.lnk", path);
                DeleteFileW(lnk);
            }
            // Remove Desktop shortcut
            if (SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, path) == S_OK) {
                StringCchPrintfW(lnk, MAX_PATH, L"%s\\KeyBeep.lnk", path);
                DeleteFileW(lnk);
            }
            // Schedule self-deletion of exe and folder
            SelfUninstall();
            MessageBoxW(NULL, L"KeyBeep has been uninstalled.",
                L"Uninstall", MB_ICONINFORMATION);
        }
        return 0;
    }

    // Prevent multiple instances
    HANDLE hMutex = CreateMutexW(NULL, TRUE, L"KeyBeepMutex");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        MessageBoxW(NULL, L"KeyBeep is already running!", L"KeyBeep", MB_ICONINFORMATION);
        return 0;
    }

    // Init common controls
    INITCOMMONCONTROLSEX icc = { sizeof(icc), ICC_WIN95_CLASSES };
    InitCommonControlsEx(&icc);

    // Default state
    ZeroMemory(&g, sizeof(g));
    g.triggerVK = 0;
    g.soundType = SOUND_BEEP_MID;
    g.enabled   = true;

    LoadSettings();

    // Register window class
    WNDCLASSEXW wc = {};
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = WndProc;
    wc.hInstance     = hInstance;
    wc.hCursor       = LoadCursorW(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"KeyBeepWnd";
    wc.hIcon         = LoadIconW(hInstance, MAKEINTRESOURCEW(IDI_MAIN));
    wc.hIconSm       = (HICON)LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_MAIN), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR);
    if (!wc.hIcon)   wc.hIcon   = LoadIconW(NULL, IDI_APPLICATION);
    if (!wc.hIconSm) wc.hIconSm = LoadIconW(NULL, IDI_APPLICATION);
    RegisterClassExW(&wc);

    // Create window
    HWND hwnd = CreateWindowExW(0, L"KeyBeepWnd", L"KeyBeep",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, 400, 345,
        NULL, NULL, hInstance, NULL);

    // Fit the window to the controls (the language rows depend on the language list)
    RECT cr;
    GetClientRect(hwnd, &cr);
    RECT wr = { 0, 0, cr.right, g.clientHeight };
    AdjustWindowRectEx(&wr, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE, 0);
    SetWindowPos(hwnd, NULL, 0, 0, wr.right - wr.left, wr.bottom - wr.top, SWP_NOMOVE | SWP_NOZORDER);

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);

    // Install global keyboard hook
    g.hKeyboardHook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboardProc,
                                         hInstance, 0);

    // Message loop
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    ReleaseMutex(hMutex);
    CloseHandle(hMutex);
    return (int)msg.wParam;
}
