/* Volume 3 (Blood) setup wizard.
 * Installs volume3.exe (embedded as a resource) to
 * %LOCALAPPDATA%\Programs\Volume 3 without admin rights, creates
 * Start Menu + Desktop shortcuts, registers autostart + uninstaller,
 * seeds a default config with OSD + scroll-area highlight on, then
 * auto-opens the app (settings window + OSD popup + area highlight).
 * Run with /uninstall (the installed uninstall.exe) to remove it.
 */
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>
#include <objbase.h>
#include <tlhelp32.h>
#include <commctrl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define IDR_PAYLOAD 101
#define ID_INSTALL 1001
#define ID_CANCEL 1002
#define ID_CHK_AUTOSTART 1003
#define ID_CHK_DESKTOP 1004
#define ID_CHK_OPEN 1005
#define ID_STATUS 1006
#define ID_PROGRESS 1007

static HWND g_wnd, g_status, g_progress;
static int g_uninstall_mode = 0;

static void status(const wchar_t *text) {
    if (g_status) SetWindowTextW(g_status, text);
    if (g_wnd) UpdateWindow(g_wnd);
}
static void progress(int pct) {
    if (g_progress) SendMessageW(g_progress, 0x0402 /*PBM_SETPOS*/, pct, 0);
}

static void install_dir(wchar_t *out, int cap) {
    wchar_t local[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, local)))
        _snwprintf(out, cap, L"%s\\Programs\\Volume 3", local);
    else
        _snwprintf(out, cap, L"C:\\Volume 3");
}
static void appdata_dir(wchar_t *out, int cap) {
    wchar_t appdata[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_APPDATA, NULL, 0, appdata)))
        _snwprintf(out, cap, L"%s\\Volume 3", appdata);
    else
        _snwprintf(out, cap, L"C:\\Volume 3");
}

static void kill_running_app(void) {
    DWORD self = GetCurrentProcessId();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W pe = {sizeof(pe)};
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID == self) continue;
            if (!_wcsicmp(pe.szExeFile, L"volume3.exe") ||
                !_wcsicmp(pe.szExeFile, L"Volume3-Blood.exe") ||
                !_wcsicmp(pe.szExeFile, L"Volume3-Blood-settings.exe") ||
                !_wcsicmp(pe.szExeFile, L"Volume3-Blood-generic.exe")) {
                HANDLE proc = OpenProcess(PROCESS_TERMINATE, FALSE, pe.th32ProcessID);
                if (proc) {
                    TerminateProcess(proc, 0);
                    WaitForSingleObject(proc, 3000);
                    CloseHandle(proc);
                }
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
}

static int write_file(const wchar_t *path, const void *data, DWORD size) {
    HANDLE f = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    if (f == INVALID_HANDLE_VALUE) return 0;
    DWORD written = 0;
    int ok = WriteFile(f, data, size, &written, NULL) && written == size;
    CloseHandle(f);
    return ok;
}

static void make_shortcut(const wchar_t *link_path, const wchar_t *target,
                          const wchar_t *args, const wchar_t *workdir) {
    IShellLinkW *link = NULL;
    if (FAILED(CoCreateInstance(&CLSID_ShellLink, NULL, CLSCTX_INPROC_SERVER,
                                &IID_IShellLinkW, (void **)&link)))
        return;
    IShellLinkW_SetPath(link, target);
    if (args) IShellLinkW_SetArguments(link, args);
    if (workdir) IShellLinkW_SetWorkingDirectory(link, workdir);
    IShellLinkW_SetDescription(link, L"Volume 3 - scroll volume control");
    IShellLinkW_SetIconLocation(link, target, 0);
    IPersistFile *persist = NULL;
    if (SUCCEEDED(IShellLinkW_QueryInterface(link, &IID_IPersistFile, (void **)&persist))) {
        IPersistFile_Save(persist, link_path, TRUE);
        IPersistFile_Release(persist);
    }
    IShellLinkW_Release(link);
}

static void reg_set(HKEY root, const wchar_t *subkey, const wchar_t *name,
                    const wchar_t *value) {
    HKEY key;
    if (RegCreateKeyExW(root, subkey, 0, NULL, 0, KEY_WRITE, NULL, &key, NULL) == ERROR_SUCCESS) {
        RegSetValueExW(key, name, 0, REG_SZ, (const BYTE *)value,
                       (DWORD)((wcslen(value) + 1) * sizeof(wchar_t)));
        RegCloseKey(key);
    }
}
static void reg_delete_value(HKEY root, const wchar_t *subkey, const wchar_t *name) {
    HKEY key;
    if (RegOpenKeyExW(root, subkey, 0, KEY_WRITE, &key) == ERROR_SUCCESS) {
        RegDeleteValueW(key, name);
        RegCloseKey(key);
    }
}

static void seed_default_config(void) {
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    appdata_dir(dir, MAX_PATH);
    SHCreateDirectoryExW(NULL, dir, NULL);
    _snwprintf(path, MAX_PATH, L"%s\\volume3.ini", dir);
    if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES) return;
    int sw = GetSystemMetrics(SM_CXSCREEN);
    int sh = GetSystemMetrics(SM_CYSCREEN);
    char ini[2048];
    int n = snprintf(ini, sizeof(ini),
        "[general]\nstart_at_login=1\ndisable_in_fullscreen=1\nallow_fullscreen_video=1\n\n"
        "[osd]\nenabled=1\nduration_ms=1200\nposition=0\ntheme=0\naccent_rgb=3702248\n"
        "hide_in_fullscreen=1\nshow_percentage=1\nshow_target=1\n\n"
        "[night]\nenabled=0\nstart_hour=22\nend_hour=7\nmax_volume=0.3\n\n"
        "[zones]\ncount=1\n\n"
        "[zone.0]\nid=zone-1\nname=Windows Taskbar\nedge=bottom\nx=0\ny=%d\nw=%d\nh=48\n"
        "enabled=1\nshow_highlight=1\ntarget_kind=master\ntarget_app=\nstep=2\n"
        "acceleration=0\ninvert=0\nmiddle_click_mute=0\n"
        "min_volume=0\nmax_volume=1\nsoft_start_limit=0\n",
        sh - 48, sw);
    write_file(path, ini, (DWORD)n);
}

static int do_install(void) {
    wchar_t dir[MAX_PATH], exe_path[MAX_PATH], uninst_path[MAX_PATH], self[MAX_PATH];
    install_dir(dir, MAX_PATH);
    _snwprintf(exe_path, MAX_PATH, L"%s\\volume3.exe", dir);
    _snwprintf(uninst_path, MAX_PATH, L"%s\\uninstall.exe", dir);
    GetModuleFileNameW(NULL, self, MAX_PATH);

    status(L"Closing running Volume 3...");
    progress(10);
    kill_running_app();
    Sleep(300);

    status(L"Creating install folder...");
    progress(20);
    SHCreateDirectoryExW(NULL, dir, NULL);

    status(L"Installing volume3.exe (settings, OSD, scroll areas)...");
    progress(40);
    HRSRC res = FindResourceW(NULL, MAKEINTRESOURCEW(IDR_PAYLOAD), MAKEINTRESOURCEW(10));
    if (!res) return 0;
    HGLOBAL loaded = LoadResource(NULL, res);
    DWORD size = SizeofResource(NULL, res);
    const void *data = LockResource(loaded);
    if (!data || !write_file(exe_path, data, size)) return 0;

    status(L"Installing uninstaller...");
    progress(55);
    CopyFileW(self, uninst_path, FALSE);

    status(L"Writing default config (OSD + area highlight on)...");
    progress(65);
    seed_default_config();

    status(L"Creating shortcuts...");
    progress(75);
    wchar_t folder[MAX_PATH], link[MAX_PATH];
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PROGRAMS, NULL, 0, folder))) {
        wchar_t start_dir[MAX_PATH];
        _snwprintf(start_dir, MAX_PATH, L"%s\\Volume 3", folder);
        SHCreateDirectoryExW(NULL, start_dir, NULL);
        _snwprintf(link, MAX_PATH, L"%s\\Volume 3.lnk", start_dir);
        make_shortcut(link, exe_path, NULL, dir);
        _snwprintf(link, MAX_PATH, L"%s\\Uninstall Volume 3.lnk", start_dir);
        make_shortcut(link, uninst_path, L"/uninstall", dir);
    }
    if (IsDlgButtonChecked(g_wnd, ID_CHK_DESKTOP) == BST_CHECKED &&
        SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, folder))) {
        _snwprintf(link, MAX_PATH, L"%s\\Volume 3.lnk", folder);
        make_shortcut(link, exe_path, NULL, dir);
    }

    status(L"Registering autostart + uninstall entry...");
    progress(85);
    if (IsDlgButtonChecked(g_wnd, ID_CHK_AUTOSTART) == BST_CHECKED) {
        wchar_t cmd[MAX_PATH + 32];
        _snwprintf(cmd, MAX_PATH + 32, L"\"%s\" --minimized", exe_path);
        reg_set(HKEY_CURRENT_USER,
                L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                L"Volume 3", cmd);
    } else {
        reg_delete_value(HKEY_CURRENT_USER,
                         L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                         L"Volume 3");
    }
    const wchar_t *uninst_key =
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Volume 3";
    reg_set(HKEY_CURRENT_USER, uninst_key, L"DisplayName", L"Volume 3 (Blood)");
    wchar_t uninst_cmd[MAX_PATH + 32];
    _snwprintf(uninst_cmd, MAX_PATH + 32, L"\"%s\" /uninstall", uninst_path);
    reg_set(HKEY_CURRENT_USER, uninst_key, L"UninstallString", uninst_cmd);
    reg_set(HKEY_CURRENT_USER, uninst_key, L"InstallLocation", dir);
    reg_set(HKEY_CURRENT_USER, uninst_key, L"DisplayIcon", exe_path);
    reg_set(HKEY_CURRENT_USER, uninst_key, L"Publisher", L"Samrat");
    reg_set(HKEY_CURRENT_USER, uninst_key, L"DisplayVersion", L"1.0");

    progress(100);
    status(L"Installed successfully!");
    if (IsDlgButtonChecked(g_wnd, ID_CHK_OPEN) == BST_CHECKED) {
        status(L"Opening Volume 3 (settings + OSD + scroll area)...");
        ShellExecuteW(NULL, L"open", exe_path, NULL, dir, SW_SHOWNORMAL);
    }
    return 1;
}

static void do_uninstall(void) {
    wchar_t dir[MAX_PATH], path[MAX_PATH], folder[MAX_PATH];
    install_dir(dir, MAX_PATH);
    status(L"Closing Volume 3...");
    progress(15);
    kill_running_app();
    Sleep(300);
    status(L"Removing shortcuts...");
    progress(35);
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_PROGRAMS, NULL, 0, folder))) {
        _snwprintf(path, MAX_PATH, L"%s\\Volume 3\\Volume 3.lnk", folder);
        DeleteFileW(path);
        _snwprintf(path, MAX_PATH, L"%s\\Volume 3\\Uninstall Volume 3.lnk", folder);
        DeleteFileW(path);
        _snwprintf(path, MAX_PATH, L"%s\\Volume 3", folder);
        RemoveDirectoryW(path);
    }
    if (SUCCEEDED(SHGetFolderPathW(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0, folder))) {
        _snwprintf(path, MAX_PATH, L"%s\\Volume 3.lnk", folder);
        DeleteFileW(path);
    }
    status(L"Removing autostart + registry...");
    progress(55);
    reg_delete_value(HKEY_CURRENT_USER,
                     L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", L"Volume 3");
    RegDeleteKeyW(HKEY_CURRENT_USER,
                  L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Volume 3");
    status(L"Removing program files...");
    progress(75);
    _snwprintf(path, MAX_PATH, L"%s\\volume3.exe", dir);
    DeleteFileW(path);
    progress(100);
    status(L"Volume 3 uninstalled. Config kept in AppData.");
    /* Self-delete the uninstaller + folder after exit. */
    wchar_t self[MAX_PATH], cmd[MAX_PATH * 2 + 128];
    GetModuleFileNameW(NULL, self, MAX_PATH);
    _snwprintf(cmd, MAX_PATH * 2 + 128,
        L"/c ping 127.0.0.1 -n 3 > nul & del \"%s\" & rmdir \"%s\"", self, dir);
    ShellExecuteW(NULL, L"open", L"cmd.exe", cmd, NULL, SW_HIDE);
}

static LRESULT CALLBACK setup_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id == ID_CANCEL) {
            DestroyWindow(hwnd);
            return 0;
        }
        if (id == ID_INSTALL) {
            EnableWindow(GetDlgItem(hwnd, ID_INSTALL), FALSE);
            EnableWindow(GetDlgItem(hwnd, ID_CANCEL), FALSE);
            if (g_uninstall_mode) {
                do_uninstall();
                SetWindowTextW(GetDlgItem(hwnd, ID_INSTALL), L"Done");
            } else if (do_install()) {
                SetWindowTextW(GetDlgItem(hwnd, ID_INSTALL), L"Done");
            } else {
                status(L"Install failed. Close Volume 3 and try again.");
                SetWindowTextW(GetDlgItem(hwnd, ID_INSTALL), L"Retry");
            }
            EnableWindow(GetDlgItem(hwnd, ID_INSTALL), TRUE);
            SetWindowLongPtrW(GetDlgItem(hwnd, ID_INSTALL), GWLP_ID, ID_CANCEL);
            return 0;
        }
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)wp;
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(226, 232, 240));
        static HBRUSH bg = NULL;
        if (!bg) bg = CreateSolidBrush(RGB(9, 13, 24));
        return (LRESULT)bg;
    }
    case WM_ERASEBKGND: {
        RECT rc;
        GetClientRect(hwnd, &rc);
        HBRUSH bg = CreateSolidBrush(RGB(9, 13, 24));
        FillRect((HDC)wp, &rc, bg);
        DeleteObject(bg);
        return 1;
    }
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmdline, int show) {
    (void)prev; (void)show;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_PROGRESS_CLASS};
    InitCommonControlsEx(&icc);
    g_uninstall_mode = cmdline && strstr(cmdline, "/uninstall") != NULL;

    HFONT font = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HFONT title_font = CreateFontW(-26, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");

    WNDCLASSW wc = {0};
    wc.lpfnWndProc = setup_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
    wc.lpszClassName = L"Volume3Setup";
    RegisterClassW(&wc);

    int w = 560, h = 440;
    int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;
    g_wnd = CreateWindowExW(0, L"Volume3Setup",
        g_uninstall_mode ? L"Uninstall Volume 3" : L"Volume 3 Setup",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU,
        x, y, w, h, NULL, NULL, inst, NULL);
    if (!g_wnd) return 1;

    HWND title = CreateWindowExW(0, L"STATIC",
        g_uninstall_mode ? L"Uninstall Volume 3" : L"Volume 3",
        WS_CHILD | WS_VISIBLE, 28, 22, 480, 36, g_wnd, NULL, inst, NULL);
    SendMessageW(title, WM_SETFONT, (WPARAM)title_font, TRUE);
    HWND sub = CreateWindowExW(0, L"STATIC",
        g_uninstall_mode
            ? L"This removes Volume 3, its shortcuts and autostart.\nYour settings in AppData are kept."
            : L"Scroll on the taskbar / screen edge to change volume.\n"
              L"Settings app, 24 OSD themes, scroll areas, audio mixer,\n"
              L"fullscreen YouTube/video volume. No admin needed.",
        WS_CHILD | WS_VISIBLE, 28, 66, 500, 64, g_wnd, NULL, inst, NULL);
    SendMessageW(sub, WM_SETFONT, (WPARAM)font, TRUE);

    wchar_t dir[MAX_PATH], loc[512];
    install_dir(dir, MAX_PATH);
    _snwprintf(loc, 512, L"Install location: %s", dir);
    HWND loc_label = CreateWindowExW(0, L"STATIC", loc,
        WS_CHILD | WS_VISIBLE, 28, 138, 500, 22, g_wnd, NULL, inst, NULL);
    SendMessageW(loc_label, WM_SETFONT, (WPARAM)font, TRUE);

    if (!g_uninstall_mode) {
        struct { const wchar_t *text; int id; int y; } checks[3] = {
            {L"Start automatically with Windows (tray)", ID_CHK_AUTOSTART, 172},
            {L"Create Desktop shortcut", ID_CHK_DESKTOP, 204},
            {L"Open Volume 3 now (settings + OSD + scroll area)", ID_CHK_OPEN, 236},
        };
        for (int i = 0; i < 3; i++) {
            HWND chk = CreateWindowExW(0, L"BUTTON", checks[i].text,
                WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                28, checks[i].y, 500, 26, g_wnd,
                (HMENU)(INT_PTR)checks[i].id, inst, NULL);
            SendMessageW(chk, WM_SETFONT, (WPARAM)font, TRUE);
            SendMessageW(chk, BM_SETCHECK, BST_CHECKED, 0);
        }
    }

    g_progress = CreateWindowExW(0, PROGRESS_CLASSW, L"",
        WS_CHILD | WS_VISIBLE, 28, 282, 500, 18, g_wnd,
        (HMENU)(INT_PTR)ID_PROGRESS, inst, NULL);
    SendMessageW(g_progress, 0x0406 /*PBM_SETRANGE32*/, 0, 100);
    g_status = CreateWindowExW(0, L"STATIC",
        g_uninstall_mode ? L"Ready to uninstall." : L"Ready to install.",
        WS_CHILD | WS_VISIBLE, 28, 308, 500, 22, g_wnd,
        (HMENU)(INT_PTR)ID_STATUS, inst, NULL);
    SendMessageW(g_status, WM_SETFONT, (WPARAM)font, TRUE);

    HWND install_btn = CreateWindowExW(0, L"BUTTON",
        g_uninstall_mode ? L"Uninstall" : L"Install",
        WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
        300, 352, 110, 36, g_wnd, (HMENU)(INT_PTR)ID_INSTALL, inst, NULL);
    SendMessageW(install_btn, WM_SETFONT, (WPARAM)font, TRUE);
    HWND cancel_btn = CreateWindowExW(0, L"BUTTON", L"Cancel",
        WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
        418, 352, 110, 36, g_wnd, (HMENU)(INT_PTR)ID_CANCEL, inst, NULL);
    SendMessageW(cancel_btn, WM_SETFONT, (WPARAM)font, TRUE);

    ShowWindow(g_wnd, SW_SHOW);
    UpdateWindow(g_wnd);
    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CoUninitialize();
    return 0;
}
