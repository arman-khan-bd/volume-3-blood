/* Volume 3 Windows host shim for the Blood app.
 *
 * Blood owns every decision (zones, step, caps, guards, OSD theme and
 * placement, config). This file only does what Blood cannot do itself:
 * the low-level mouse hook, tray icon + menu, global hotkeys, WASAPI
 * volume (master / microphone / per-app / app-under-cursor), the OSD
 * popup window, click-through area highlight, autostart registry entry.
 *
 * Events are queued for Blood to poll (v3_poll_event); Blood answers with
 * v3_set_volume / v3_show_osd / v3_tray_tooltip. On non-Windows builds
 * every entry point is a stub that reports "unavailable", so the Blood
 * package still checks, tests and runs (interactive mode) anywhere.
 */
#include <stdint.h>
#include <stddef.h>
#include <string.h>

#ifndef _WIN32

int64_t v3_host_start(void) { return 0; }
void v3_host_stop(void) {}
int64_t v3_poll_event(int64_t *out, size_t n) { (void)out; (void)n; return 0; }
void v3_clear_zones(void) {}
void v3_set_zone(int64_t i, int64_t x, int64_t y, int64_t w, int64_t h, int64_t en, int64_t mm) {
    (void)i; (void)x; (void)y; (void)w; (void)h; (void)en; (void)mm;
}
void v3_set_guard(int64_t panic, int64_t disable_fs, int64_t allow_video) { (void)panic; (void)disable_fs; (void)allow_video; }
void v3_set_highlight(int64_t on) { (void)on; }
int64_t v3_is_fullscreen(void) { return 0; }
int64_t v3_foreground_info(uint8_t *out, size_t n) { (void)out; (void)n; return 0; }
int64_t v3_screen(int64_t *out, size_t n) { (void)out; (void)n; return 0; }
int64_t v3_local_hour(void) { return 14; }
int64_t v3_now_ms(void) { return 0; }
void v3_sleep_ms(int64_t ms) { (void)ms; }
double v3_get_volume(int64_t kind, const uint8_t *app, size_t n) {
    (void)kind; (void)app; (void)n; return -1.0;
}
int64_t v3_set_volume(int64_t kind, const uint8_t *app, size_t n, double vol) {
    (void)kind; (void)app; (void)n; (void)vol; return 0;
}
int64_t v3_get_muted(int64_t kind, const uint8_t *app, size_t n) {
    (void)kind; (void)app; (void)n; return 0;
}
int64_t v3_set_muted(int64_t kind, const uint8_t *app, size_t n, int64_t muted) {
    (void)kind; (void)app; (void)n; (void)muted; return 0;
}
void v3_show_osd(int64_t x, int64_t y, int64_t w, int64_t h, int64_t pct, int64_t muted,
                 int64_t theme, int64_t accent, int64_t duration_ms,
                 const uint8_t *label, size_t n) {
    (void)x; (void)y; (void)w; (void)h; (void)pct; (void)muted; (void)theme;
    (void)accent; (void)duration_ms; (void)label; (void)n;
}
void v3_hide_osd(void) {}
void v3_tray_tooltip(const uint8_t *text, size_t n) { (void)text; (void)n; }
int64_t v3_set_autostart(int64_t on) { (void)on; return 0; }
int64_t v3_is_autostart(void) { return 0; }
int64_t v3_open_path(const uint8_t *path, size_t n) { (void)path; (void)n; return 0; }
int64_t v3_config_path(uint8_t *out, size_t n) { (void)out; (void)n; return 0; }
void v3_open_settings(void) {}

#else /* _WIN32 */

#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <knownfolders.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <audiopolicy.h>
#include <psapi.h>
#include <commctrl.h>
#include <commdlg.h>
#include <math.h>
#include <wchar.h>
#include <stdlib.h>
#include <stdio.h>

/* Event types queued for Blood (keep in sync with windows.blood). */
enum {
    EV_NONE = 0, EV_WHEEL = 1, EV_MIDDLE = 2, EV_HOTKEY_HIGHLIGHT = 3,
    EV_HOTKEY_PANIC = 4, EV_TRAY_SETTINGS = 5, EV_TRAY_HIGHLIGHT = 6,
    EV_TRAY_TEST_OSD = 7, EV_TRAY_PANIC = 8, EV_TRAY_QUIT = 9,
    EV_TRAY_TOGGLE_ZONES = 10, EV_SETTINGS_SAVED = 11
};

#define MAX_ZONES 16
#define QUEUE_CAP 128
#define WM_APP_TRAY (WM_APP + 10)
#define WM_APP_OSD_SHOW (WM_APP + 11)
#define WM_APP_HIGHLIGHT (WM_APP + 12)
#define WM_APP_SETTINGS (WM_APP + 13)
#define HK_HIGHLIGHT 1
#define HK_PANIC 2
#define TIMER_OSD_HIDE 1

typedef struct { int64_t type, x, y, data, ts; } Event;
typedef struct { LONG x, y, w, h; int enabled, middle_mute; } Zone;

static CRITICAL_SECTION g_lock;
static int g_lock_ready = 0;
static Event g_queue[QUEUE_CAP];
static int g_q_head = 0, g_q_tail = 0;
static Zone g_zones[MAX_ZONES];
static int g_zone_count = 0;
static volatile LONG g_panic = 0;
static volatile LONG g_disable_fs = 1;
static volatile LONG g_allow_video = 1;
static volatile LONG g_osd_radius = 18;
static volatile LONG g_highlight = 0;
static volatile LONG g_running = 0;
static DWORD g_last_cursor_pid = 0;

static HANDLE g_thread = NULL;
static DWORD g_thread_id = 0;
static HWND g_host_wnd = NULL;
static HWND g_osd_wnd = NULL;
static HWND g_highlight_wnds[MAX_ZONES];
static HHOOK g_hook = NULL;
static HANDLE g_mutex = NULL;
static NOTIFYICONDATAW g_nid;

/* OSD paint state, written by Blood thread, read by UI thread. */
static struct {
    LONG x, y, w, h;
    int pct, muted, theme;
    DWORD accent;
    int duration_ms;
    wchar_t label[128];
} g_osd;

static void lock(void) { if (g_lock_ready) EnterCriticalSection(&g_lock); }
static void unlock(void) { if (g_lock_ready) LeaveCriticalSection(&g_lock); }

static void open_settings_window(void);
static void queue_event(int64_t type, int64_t x, int64_t y, int64_t data) {
    lock();
    int next = (g_q_tail + 1) % QUEUE_CAP;
    if (next != g_q_head) {
        g_queue[g_q_tail].type = type;
        g_queue[g_q_tail].x = x;
        g_queue[g_q_tail].y = y;
        g_queue[g_q_tail].data = data;
        g_queue[g_q_tail].ts = (int64_t)GetTickCount64();
        g_q_tail = next;
    }
    unlock();
}

int64_t v3_poll_event(int64_t *out, size_t n) {
    if (!out || n < 5) return 0;
    lock();
    if (g_q_head == g_q_tail) { unlock(); return 0; }
    Event e = g_queue[g_q_head];
    g_q_head = (g_q_head + 1) % QUEUE_CAP;
    unlock();
    out[0] = e.type; out[1] = e.x; out[2] = e.y; out[3] = e.data; out[4] = e.ts;
    return 1;
}

int64_t v3_now_ms(void) { return (int64_t)GetTickCount64(); }
void v3_sleep_ms(int64_t ms) { Sleep((DWORD)(ms < 0 ? 0 : ms)); }
int64_t v3_local_hour(void) {
    SYSTEMTIME st;
    GetLocalTime(&st);
    return st.wHour;
}

int64_t v3_screen(int64_t *out, size_t n) {
    if (!out || n < 5) return 0;
    HMONITOR mon = MonitorFromPoint((POINT){0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(mon, &mi)) {
        out[0] = mi.rcMonitor.left;
        out[1] = mi.rcMonitor.top;
        out[2] = mi.rcMonitor.right - mi.rcMonitor.left;
        out[3] = mi.rcMonitor.bottom - mi.rcMonitor.top;
    } else {
        out[0] = 0; out[1] = 0;
        out[2] = GetSystemMetrics(SM_CXSCREEN);
        out[3] = GetSystemMetrics(SM_CYSCREEN);
    }
    UINT dpi = 96;
    HDC dc = GetDC(NULL);
    if (dc) { dpi = (UINT)GetDeviceCaps(dc, LOGPIXELSX); ReleaseDC(NULL, dc); }
    out[4] = (int64_t)dpi * 1000 / 96;
    return 1;
}

/* Same fullscreen rule as the C++ OsdWindow::is_foreground_fullscreen. */
int64_t v3_is_fullscreen(void) {
    HWND fg = GetForegroundWindow();
    if (!fg || fg == GetDesktopWindow() || fg == GetShellWindow()) return 0;
    wchar_t cls[128];
    if (GetClassNameW(fg, cls, 128) > 0) {
        if (!wcscmp(cls, L"WorkerW") || !wcscmp(cls, L"Progman") ||
            !wcscmp(cls, L"Shell_TrayWnd") || !wcscmp(cls, L"Shell_SecondaryTrayWnd") ||
            !wcscmp(cls, L"NotifyIconOverflowWindow") ||
            !wcscmp(cls, L"Windows.UI.Core.CoreWindow")) return 0;
    }
    LONG_PTR style = GetWindowLongPtrW(fg, GWL_STYLE);
    if ((style & WS_CHILD) || (style & WS_CAPTION) == WS_CAPTION) return 0;
    HMONITOR mon = MonitorFromWindow(fg, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return 0;
    RECT rc;
    if (!GetWindowRect(fg, &rc)) return 0;
    return (rc.right - rc.left) >= (mi.rcMonitor.right - mi.rcMonitor.left) &&
           (rc.bottom - rc.top) >= (mi.rcMonitor.bottom - mi.rcMonitor.top);
}

void v3_clear_zones(void) { lock(); g_zone_count = 0; unlock(); }

void v3_set_zone(int64_t i, int64_t x, int64_t y, int64_t w, int64_t h,
                 int64_t enabled, int64_t middle_mute) {
    if (i < 0 || i >= MAX_ZONES) return;
    lock();
    g_zones[i].x = (LONG)x; g_zones[i].y = (LONG)y;
    g_zones[i].w = (LONG)w; g_zones[i].h = (LONG)h;
    g_zones[i].enabled = enabled != 0;
    g_zones[i].middle_mute = middle_mute != 0;
    if (i + 1 > g_zone_count) g_zone_count = (int)i + 1;
    unlock();
}

void v3_set_guard(int64_t panic, int64_t disable_fs, int64_t allow_video) {
    InterlockedExchange(&g_panic, panic != 0);
    InterlockedExchange(&g_disable_fs, disable_fs != 0);
    InterlockedExchange(&g_allow_video, allow_video != 0);
}

/* Foreground process basename + window title, for Blood's
 * is_video_foreground() and the hook's own fullscreen-video check. */
static void foreground_names(wchar_t *proc, int proc_cap, wchar_t *title, int title_cap) {
    proc[0] = 0;
    title[0] = 0;
    HWND fg = GetForegroundWindow();
    if (!fg) return;
    GetWindowTextW(fg, title, title_cap);
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (!pid) return;
    HANDLE handle = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!handle) return;
    wchar_t path[MAX_PATH];
    DWORD len = MAX_PATH;
    if (QueryFullProcessImageNameW(handle, 0, path, &len)) {
        const wchar_t *base = wcsrchr(path, L'\\');
        base = base ? base + 1 : path;
        wcsncpy(proc, base, proc_cap - 1);
        proc[proc_cap - 1] = 0;
    }
    CloseHandle(handle);
}

int64_t v3_foreground_info(uint8_t *out, size_t n) {
    if (!out || n == 0) return 0;
    wchar_t proc[128], title[512], joined[700];
    foreground_names(proc, 128, title, 512);
    _snwprintf(joined, 700, L"%s\n%s", proc, title);
    int len = WideCharToMultiByte(CP_UTF8, 0, joined, -1, (char *)out, (int)n, NULL, NULL);
    return len > 0 ? len - 1 : 0;
}

static int contains_ci(const wchar_t *haystack, const wchar_t *needle) {
    size_t nlen = wcslen(needle);
    if (nlen == 0) return 1;
    for (const wchar_t *p = haystack; *p; p++) {
        if (!_wcsnicmp(p, needle, nlen)) return 1;
    }
    return 0;
}

/* Mirror of Blood is_video_foreground(): players always, browsers when
 * the title shows a video site (YouTube, Netflix, ...). */
static int foreground_is_video(void) {
    wchar_t proc[128], title[512];
    foreground_names(proc, 128, title, 512);
    static const wchar_t *players[] = {
        L"vlc", L"mpv", L"mpc-hc", L"mpc-be", L"potplayer", L"kmplayer",
        L"gom", L"wmplayer", L"movies", L"media player", L"plex", L"kodi",
        L"mpc", L"smplayer", L"bsplayer", L"5kplayer", L"dvdfab", NULL
    };
    for (int i = 0; players[i]; i++)
        if (contains_ci(proc, players[i])) return 1;
    static const wchar_t *browsers[] = {
        L"chrome", L"msedge", L"firefox", L"brave", L"opera", L"vivaldi",
        L"arc", L"waterfox", L"librewolf", NULL
    };
    int is_browser = 0;
    for (int i = 0; browsers[i]; i++)
        if (contains_ci(proc, browsers[i])) is_browser = 1;
    if (!is_browser) return 0;
    static const wchar_t *sites[] = {
        L"youtube", L"vimeo", L"netflix", L"twitch", L"prime video",
        L"disney+", L"hulu", L"dailymotion", L"facebook watch", L"bilibili", NULL
    };
    for (int i = 0; sites[i]; i++)
        if (contains_ci(title, sites[i])) return 1;
    return 0;
}

void v3_set_highlight(int64_t on) {
    InterlockedExchange(&g_highlight, on != 0);
    if (g_host_wnd) PostMessageW(g_host_wnd, WM_APP_HIGHLIGHT, 0, 0);
}

/* ---------------- mouse hook ---------------- */

static const Zone *zone_at(LONG px, LONG py) {
    for (int i = 0; i < g_zone_count; i++) {
        const Zone *z = &g_zones[i];
        if (z->enabled && px >= z->x && px < z->x + z->w &&
            py >= z->y && py < z->y + z->h) return z;
    }
    return NULL;
}

static LRESULT CALLBACK mouse_proc(int code, WPARAM wp, LPARAM lp) {
    if (code < 0 || g_panic) return CallNextHookEx(NULL, code, wp, lp);
    if (wp == WM_MOUSEWHEEL || wp == WM_MBUTTONDOWN) {
        const MSLLHOOKSTRUCT *info = (const MSLLHOOKSTRUCT *)lp;
        lock();
        const Zone *z = zone_at(info->pt.x, info->pt.y);
        int matched = z != NULL;
        int middle_ok = matched && z->middle_mute;
        unlock();
        if (matched) {
            if (g_disable_fs && v3_is_fullscreen() &&
                !(g_allow_video && foreground_is_video()))
                return CallNextHookEx(NULL, code, wp, lp);
            if (wp == WM_MBUTTONDOWN && !middle_ok)
                return CallNextHookEx(NULL, code, wp, lp);
            HWND under = WindowFromPoint(info->pt);
            DWORD pid = 0;
            if (under) GetWindowThreadProcessId(under, &pid);
            g_last_cursor_pid = pid;
            if (wp == WM_MBUTTONDOWN) {
                queue_event(EV_MIDDLE, info->pt.x, info->pt.y, 0);
            } else {
                int delta = (int)(short)HIWORD(info->mouseData);
                queue_event(EV_WHEEL, info->pt.x, info->pt.y, delta);
            }
            return 1; /* swallow inside the scroll area */
        }
    }
    return CallNextHookEx(NULL, code, wp, lp);
}

/* ---------------- WASAPI ---------------- */

static IMMDevice *default_device(int capture) {
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    IMMDeviceEnumerator *en = NULL;
    IMMDevice *dev = NULL;
    if (FAILED(CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
                                &IID_IMMDeviceEnumerator, (void **)&en)))
        return NULL;
    IMMDeviceEnumerator_GetDefaultAudioEndpoint(
        en, capture ? eCapture : eRender, eConsole, &dev);
    IMMDeviceEnumerator_Release(en);
    return dev;
}

static IAudioEndpointVolume *endpoint_volume(int capture) {
    IMMDevice *dev = default_device(capture);
    if (!dev) return NULL;
    IAudioEndpointVolume *vol = NULL;
    IMMDevice_Activate(dev, &IID_IAudioEndpointVolume, CLSCTX_ALL, NULL, (void **)&vol);
    IMMDevice_Release(dev);
    return vol;
}

static void utf8_to_wide(const uint8_t *s, size_t n, wchar_t *out, int out_cap) {
    int len = MultiByteToWideChar(CP_UTF8, 0, (const char *)s, (int)n, out, out_cap - 1);
    if (len < 0) len = 0;
    out[len] = 0;
}

static int name_matches(const wchar_t *exe_path, const wchar_t *wanted) {
    const wchar_t *base = wcsrchr(exe_path, L'\\');
    base = base ? base + 1 : exe_path;
    if (!_wcsicmp(base, wanted)) return 1;
    wchar_t with_ext[260];
    _snwprintf(with_ext, 260, L"%s.exe", wanted);
    return !_wcsicmp(base, with_ext);
}

/* Finds the ISimpleAudioVolume for a process name (kind 2) or for the
 * process under the cursor at the last wheel event (kind 3). */
static ISimpleAudioVolume *app_volume(int64_t kind, const uint8_t *app, size_t n) {
    wchar_t wanted[260] = L"";
    if (kind == 2) {
        if (!app || n == 0) return NULL;
        utf8_to_wide(app, n, wanted, 260);
    }
    IMMDevice *dev = default_device(0);
    if (!dev) return NULL;
    IAudioSessionManager2 *mgr = NULL;
    IMMDevice_Activate(dev, &IID_IAudioSessionManager2, CLSCTX_ALL, NULL, (void **)&mgr);
    IMMDevice_Release(dev);
    if (!mgr) return NULL;
    IAudioSessionEnumerator *sessions = NULL;
    IAudioSessionManager2_GetSessionEnumerator(mgr, &sessions);
    IAudioSessionManager2_Release(mgr);
    if (!sessions) return NULL;
    int count = 0;
    IAudioSessionEnumerator_GetCount(sessions, &count);
    ISimpleAudioVolume *found = NULL;
    for (int i = 0; i < count && !found; i++) {
        IAudioSessionControl *ctl = NULL;
        if (FAILED(IAudioSessionEnumerator_GetSession(sessions, i, &ctl)) || !ctl)
            continue;
        IAudioSessionControl2 *ctl2 = NULL;
        IAudioSessionControl_QueryInterface(ctl, &IID_IAudioSessionControl2, (void **)&ctl2);
        DWORD pid = 0;
        if (ctl2) {
            IAudioSessionControl2_GetProcessId(ctl2, &pid);
            IAudioSessionControl2_Release(ctl2);
        }
        int match = 0;
        if (kind == 3) {
            match = pid != 0 && pid == g_last_cursor_pid;
        } else if (pid) {
            HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (proc) {
                wchar_t path[MAX_PATH];
                DWORD len = MAX_PATH;
                if (QueryFullProcessImageNameW(proc, 0, path, &len))
                    match = name_matches(path, wanted);
                CloseHandle(proc);
            }
        }
        if (match)
            IAudioSessionControl_QueryInterface(ctl, &IID_ISimpleAudioVolume, (void **)&found);
        IAudioSessionControl_Release(ctl);
    }
    IAudioSessionEnumerator_Release(sessions);
    return found;
}

/* kind: 0 master, 1 microphone, 2 named app, 3 app under cursor. */
double v3_get_volume(int64_t kind, const uint8_t *app, size_t n) {
    float v = -1.0f;
    if (kind == 0 || kind == 1) {
        IAudioEndpointVolume *vol = endpoint_volume(kind == 1);
        if (!vol) return -1.0;
        IAudioEndpointVolume_GetMasterVolumeLevelScalar(vol, &v);
        IAudioEndpointVolume_Release(vol);
    } else {
        ISimpleAudioVolume *vol = app_volume(kind, app, n);
        if (!vol) return -1.0;
        ISimpleAudioVolume_GetMasterVolume(vol, &v);
        ISimpleAudioVolume_Release(vol);
    }
    return v;
}

int64_t v3_set_volume(int64_t kind, const uint8_t *app, size_t n, double vol) {
    float v = (float)(vol < 0 ? 0 : vol > 1 ? 1 : vol);
    HRESULT hr;
    if (kind == 0 || kind == 1) {
        IAudioEndpointVolume *ep = endpoint_volume(kind == 1);
        if (!ep) return 0;
        hr = IAudioEndpointVolume_SetMasterVolumeLevelScalar(ep, v, NULL);
        IAudioEndpointVolume_Release(ep);
    } else {
        ISimpleAudioVolume *sv = app_volume(kind, app, n);
        if (!sv) return 0;
        hr = ISimpleAudioVolume_SetMasterVolume(sv, v, NULL);
        ISimpleAudioVolume_Release(sv);
    }
    return SUCCEEDED(hr);
}

int64_t v3_get_muted(int64_t kind, const uint8_t *app, size_t n) {
    BOOL muted = FALSE;
    if (kind == 0 || kind == 1) {
        IAudioEndpointVolume *ep = endpoint_volume(kind == 1);
        if (!ep) return 0;
        IAudioEndpointVolume_GetMute(ep, &muted);
        IAudioEndpointVolume_Release(ep);
    } else {
        ISimpleAudioVolume *sv = app_volume(kind, app, n);
        if (!sv) return 0;
        ISimpleAudioVolume_GetMute(sv, &muted);
        ISimpleAudioVolume_Release(sv);
    }
    return muted != FALSE;
}

int64_t v3_set_muted(int64_t kind, const uint8_t *app, size_t n, int64_t muted) {
    HRESULT hr;
    if (kind == 0 || kind == 1) {
        IAudioEndpointVolume *ep = endpoint_volume(kind == 1);
        if (!ep) return 0;
        hr = IAudioEndpointVolume_SetMute(ep, muted != 0, NULL);
        IAudioEndpointVolume_Release(ep);
    } else {
        ISimpleAudioVolume *sv = app_volume(kind, app, n);
        if (!sv) return 0;
        hr = ISimpleAudioVolume_SetMute(sv, muted != 0, NULL);
        ISimpleAudioVolume_Release(sv);
    }
    return SUCCEEDED(hr);
}

/* ---------------- OSD + highlight painting ---------------- */

static COLORREF accent_color(void) {
    DWORD rgb = g_osd.accent;
    return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}


/* Rounded equalizer columns, matching the C++ MatrixEqualizer /
 * Web3PlasmaWave painting: rounded caps, accent active columns,
 * zinc inactive columns. */
static void draw_equalizer(HDC dc, RECT area, int pct, COLORREF accent, int wave) {
    int cols = wave ? 18 : 14;
    int gap = wave ? 3 : 4;
    int total_w = area.right - area.left;
    int cw = (total_w - gap * (cols - 1)) / cols;
    if (cw < 4) cw = 4;
    int max_bh = area.bottom - area.top;
    int active = (pct * cols + 50) / 100;
    HBRUSH active_brush = CreateSolidBrush(accent);
    HPEN active_pen = CreatePen(PS_SOLID, 1, accent);
    HBRUSH idle_brush = CreateSolidBrush(RGB(39, 39, 42));
    HPEN idle_pen = CreatePen(PS_SOLID, 1, RGB(39, 39, 42));
    for (int i = 0; i < cols; i++) {
        double norm = wave
            ? 0.35 + 0.65 * fabs(sin(i * 0.55 + 0.6))
            : 0.28 + 0.72 * ((double)(i + 1) / cols);
        int ch = (int)(max_bh * norm);
        if (ch < cw) ch = cw;
        int x = area.left + i * (cw + gap);
        int radius = (int)(cw * 0.7);
        HGDIOBJ ob = SelectObject(dc, i < active ? active_brush : idle_brush);
        HGDIOBJ op = SelectObject(dc, i < active ? active_pen : idle_pen);
        RoundRect(dc, x, area.bottom - ch, x + cw, area.bottom, radius, radius);
        SelectObject(dc, ob);
        SelectObject(dc, op);
    }
    DeleteObject(active_brush);
    DeleteObject(active_pen);
    DeleteObject(idle_brush);
    DeleteObject(idle_pen);
}

static void draw_dot_matrix(HDC dc, RECT area, int pct, COLORREF accent) {
    int cols = 20, rows = 3;
    int total_w = area.right - area.left;
    int dot = 7;
    int gap_x = (total_w - cols * dot) / (cols - 1);
    int on_cols = (pct * cols + 50) / 100;
    HBRUSH on_brush = CreateSolidBrush(accent);
    HPEN on_pen = CreatePen(PS_SOLID, 1, accent);
    HBRUSH off_brush = CreateSolidBrush(RGB(39, 39, 42));
    HPEN off_pen = CreatePen(PS_SOLID, 1, RGB(39, 39, 42));
    for (int r = 0; r < rows; r++) {
        for (int i = 0; i < cols; i++) {
            int x = area.left + i * (dot + gap_x);
            int y = area.top + r * (dot + 4);
            HGDIOBJ ob = SelectObject(dc, i < on_cols ? on_brush : off_brush);
            HGDIOBJ op = SelectObject(dc, i < on_cols ? on_pen : off_pen);
            Ellipse(dc, x, y, x + dot, y + dot);
            SelectObject(dc, ob);
            SelectObject(dc, op);
        }
    }
    DeleteObject(on_brush);
    DeleteObject(on_pen);
    DeleteObject(off_brush);
    DeleteObject(off_pen);
}


/* Circular OSDs matching the C++ painting: Cyber Orb (270 degree arc
 * from bottom-left), Radar Dial (360 degree arc from top + 12 ticks),
 * Floating Mini Arc (semicircle gauge in a rounded card). Angles use
 * GDI+ convention: degrees clockwise from the +x axis, y down. */
static void draw_arc_polyline(HDC dc, int cx, int cy, int r,
                              double start_deg, double sweep_deg,
                              int width, COLORREF color) {
    if (sweep_deg <= 0.5) return;
    LOGBRUSH lb = {BS_SOLID, color, 0};
    HPEN pen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_ROUND |
                            PS_JOIN_ROUND, width, &lb, 0, NULL);
    HGDIOBJ old_pen = SelectObject(dc, pen);
    int steps = (int)(sweep_deg / 3.0) + 1;
    for (int i = 0; i <= steps; i++) {
        double ang = (start_deg + sweep_deg * i / steps) * 3.14159265 / 180.0;
        int x = cx + (int)(r * cos(ang));
        int y = cy + (int)(r * sin(ang));
        if (i == 0) MoveToEx(dc, x, y, NULL);
        else LineTo(dc, x, y);
    }
    SelectObject(dc, old_pen);
    DeleteObject(pen);
}

static void draw_circle_osd(HDC dc, RECT area, int pct, int muted,
                            COLORREF accent, int radar,
                            const wchar_t *label, HFONT big_font, HFONT small_font) {
    int aw = area.right - area.left, ah = area.bottom - area.top;
    int cx = area.left + aw / 2, cy = area.top + ah / 2;
    int rad = (aw < ah ? aw : ah) * 45 / 100;
    if (rad < 20) rad = 20;
    HBRUSH bg = CreateSolidBrush(radar ? RGB(6, 18, 24) : RGB(13, 18, 34));
    HPEN ring = CreatePen(PS_SOLID, 2, accent);
    HGDIOBJ ob = SelectObject(dc, bg);
    HGDIOBJ op = SelectObject(dc, ring);
    Ellipse(dc, cx - rad, cy - rad, cx + rad, cy + rad);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(bg);
    DeleteObject(ring);
    if (radar) {
        HPEN tick = CreatePen(PS_SOLID, 2, RGB(34, 211, 238));
        HGDIOBJ ot = SelectObject(dc, tick);
        for (int k = 0; k < 12; k++) {
            double ang = k * 3.14159265 / 6.0;
            int r1 = rad * 86 / 100, r2 = rad * 94 / 100;
            MoveToEx(dc, cx + (int)(r1 * cos(ang)), cy + (int)(r1 * sin(ang)), NULL);
            LineTo(dc, cx + (int)(r2 * cos(ang)), cy + (int)(r2 * sin(ang)));
        }
        SelectObject(dc, ot);
        DeleteObject(tick);
    }
    int arc_r = rad - 12;
    int stroke = radar ? 7 : 9;
    if (rad < 60) stroke = 5;
    double start = radar ? -90.0 : 135.0;
    double total = radar ? 360.0 : 270.0;
    draw_arc_polyline(dc, cx, cy, arc_r, start, total, stroke, RGB(39, 39, 42));
    int eff = muted ? 0 : pct;
    if (eff > 0)
        draw_arc_polyline(dc, cx, cy, arc_r, start, total * eff / 100.0,
                          stroke, accent);
    SetBkMode(dc, TRANSPARENT);
    wchar_t pct_text[32];
    if (muted) wcscpy(pct_text, L"MUTE");
    else _snwprintf(pct_text, 32, L"%d%%", pct);
    SetTextColor(dc, RGB(250, 250, 250));
    SelectObject(dc, big_font);
    RECT pr = {cx - rad, cy - 18, cx + rad, cy + 10};
    DrawTextW(dc, pct_text, -1, &pr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SetTextColor(dc, accent);
    SelectObject(dc, small_font);
    RECT tr = {cx - rad + 8, cy + 14, cx + rad - 8, cy + 34};
    DrawTextW(dc, label, -1, &tr,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

static void draw_floating_arc(HDC dc, RECT area, int pct, int muted,
                              COLORREF accent, const wchar_t *label,
                              HFONT big_font, HFONT small_font) {
    HBRUSH bg = CreateSolidBrush(RGB(12, 16, 28));
    HPEN border = CreatePen(PS_SOLID, 1, RGB(129, 140, 248));
    HGDIOBJ ob = SelectObject(dc, bg);
    HGDIOBJ op = SelectObject(dc, border);
    RoundRect(dc, area.left, area.top, area.right, area.bottom, 36, 36);
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(bg);
    DeleteObject(border);
    int aw = area.right - area.left, ah = area.bottom - area.top;
    int arc_w = aw - 48;
    int max_by_h = (ah - 28) * 155 / 100;
    if (arc_w > max_by_h) arc_w = max_by_h;
    int cx = area.left + aw / 2;
    int cy = area.top + 14 + arc_w / 2;
    int r = arc_w / 2;
    draw_arc_polyline(dc, cx, cy, r, 180.0, 180.0, 9, RGB(63, 63, 70));
    int eff = muted ? 0 : pct;
    if (eff > 0)
        draw_arc_polyline(dc, cx, cy, r, 180.0, 180.0 * eff / 100.0, 9, accent);
    SetBkMode(dc, TRANSPARENT);
    wchar_t pct_text[32];
    if (muted) wcscpy(pct_text, L"MUTE");
    else _snwprintf(pct_text, 32, L"%d%%", pct);
    SetTextColor(dc, RGB(250, 250, 250));
    SelectObject(dc, big_font);
    RECT pr = {area.left, area.top + ah * 44 / 100, area.right,
               area.top + ah * 44 / 100 + 30};
    DrawTextW(dc, pct_text, -1, &pr, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SetTextColor(dc, RGB(161, 161, 170));
    SelectObject(dc, small_font);
    RECT tr = {area.left + 12, area.bottom - 26, area.right - 12, area.bottom - 6};
    DrawTextW(dc, label, -1, &tr,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
}

static void paint_osd(HWND hwnd) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);
    int w = rc.right, h = rc.bottom;
    if (g_osd.theme == 9 || g_osd.theme == 16 || g_osd.theme == 18) {
        HFONT big = CreateFontW(-24, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        HFONT small = CreateFontW(-13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        if (g_osd.theme == 18)
            draw_floating_arc(dc, rc, g_osd.pct, g_osd.muted,
                              accent_color(), g_osd.label, big, small);
        else
            draw_circle_osd(dc, rc, g_osd.pct, g_osd.muted, accent_color(),
                            g_osd.theme == 16, g_osd.label, big, small);
        DeleteObject(big);
        DeleteObject(small);
        EndPaint(hwnd, &ps);
        return;
    }
    /* Frosted Light Glass (21) is the one light theme; the rest are dark. */
    COLORREF bg = g_osd.theme == 21 ? RGB(250, 250, 250) : RGB(9, 9, 11);
    COLORREF fg = g_osd.theme == 21 ? RGB(9, 9, 11) : RGB(250, 250, 250);
    HBRUSH bg_brush = CreateSolidBrush(bg);
    HPEN border = CreatePen(PS_SOLID, 1, accent_color());
    HGDIOBJ old_brush = SelectObject(dc, bg_brush);
    HGDIOBJ old_pen = SelectObject(dc, border);
    int radius = g_osd.theme == 12 || g_osd.theme == 5 ? h : (int)g_osd_radius * 2;
    RoundRect(dc, 0, 0, w, h, radius, radius);
    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    DeleteObject(bg_brush);
    DeleteObject(border);

    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, fg);
    HFONT font = CreateFontW(-16, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
                             DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                             CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
    HGDIOBJ old_font = SelectObject(dc, font);
    wchar_t pct_text[32];
    if (g_osd.muted) wcscpy(pct_text, L"MUTED");
    else _snwprintf(pct_text, 32, L"%d%%", g_osd.pct);
    RECT label_rc = {16, 8, w - 76, 32};
    DrawTextW(dc, g_osd.label, -1, &label_rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    RECT pct_rc = {w - 72, 8, w - 14, 32};
    DrawTextW(dc, pct_text, -1, &pct_rc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dc, old_font);
    DeleteObject(font);

    /* Volume bar (vertical tower theme draws a column instead). */
    int filled_pct = g_osd.muted ? 0 : g_osd.pct;
    HBRUSH track = CreateSolidBrush(g_osd.theme == 21 ? RGB(228, 228, 231) : RGB(39, 39, 42));
    HBRUSH fill = CreateSolidBrush(accent_color());
    if (g_osd.theme == 11 || g_osd.theme == 15) {
        RECT eq_rc = {16, h - 50, w - 16, h - 14};
        draw_equalizer(dc, eq_rc, filled_pct, accent_color(), g_osd.theme == 15);
    } else if (g_osd.theme == 14) {
        RECT dot_rc = {16, h - 44, w - 16, h - 14};
        draw_dot_matrix(dc, dot_rc, filled_pct, accent_color());
    } else if (g_osd.theme == 2) {
        RECT track_rc = {w / 2 - 10, 40, w / 2 + 10, h - 16};
        FillRect(dc, &track_rc, track);
        int fh = (track_rc.bottom - track_rc.top) * filled_pct / 100;
        RECT fill_rc = {track_rc.left, track_rc.bottom - fh, track_rc.right, track_rc.bottom};
        FillRect(dc, &fill_rc, fill);
    } else {
        RECT track_rc = {16, h - 26, w - 16, h - 16};
        FillRect(dc, &track_rc, track);
        RECT fill_rc = {track_rc.left, track_rc.top,
                        track_rc.left + (track_rc.right - track_rc.left) * filled_pct / 100,
                        track_rc.bottom};
        FillRect(dc, &fill_rc, fill);
    }
    DeleteObject(track);
    DeleteObject(fill);
    EndPaint(hwnd, &ps);
}

static LRESULT CALLBACK osd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) { paint_osd(hwnd); return 0; }
    if (msg == WM_TIMER && wp == TIMER_OSD_HIDE) {
        KillTimer(hwnd, TIMER_OSD_HIDE);
        ShowWindow(hwnd, SW_HIDE);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void v3_show_osd(int64_t x, int64_t y, int64_t w, int64_t h, int64_t pct, int64_t muted,
                 int64_t theme, int64_t accent, int64_t duration_ms,
                 const uint8_t *label, size_t n) {
    lock();
    g_osd.x = (LONG)x; g_osd.y = (LONG)y; g_osd.w = (LONG)w; g_osd.h = (LONG)h;
    g_osd.pct = (int)pct; g_osd.muted = muted != 0; g_osd.theme = (int)theme;
    g_osd.accent = (DWORD)accent;
    g_osd.duration_ms = (int)(duration_ms < 300 ? 300 : duration_ms > 6000 ? 6000 : duration_ms);
    if (label && n) utf8_to_wide(label, n, g_osd.label, 128);
    else wcscpy(g_osd.label, L"Master Volume");
    unlock();
    if (g_host_wnd) PostMessageW(g_host_wnd, WM_APP_OSD_SHOW, 0, 0);
}

void v3_hide_osd(void) {
    if (g_osd_wnd) ShowWindow(g_osd_wnd, SW_HIDE);
}

static LRESULT CALLBACK highlight_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        HBRUSH brush = CreateSolidBrush(RGB(56, 189, 248));
        FrameRect(dc, &rc, brush);
        InflateRect(&rc, -1, -1);
        FrameRect(dc, &rc, brush);
        DeleteObject(brush);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void sync_highlight_windows(HINSTANCE inst) {
    lock();
    int count = g_zone_count;
    Zone zones[MAX_ZONES];
    memcpy(zones, g_zones, sizeof(zones));
    unlock();
    for (int i = 0; i < MAX_ZONES; i++) {
        if (i < count && g_highlight && zones[i].enabled) {
            if (!g_highlight_wnds[i]) {
                g_highlight_wnds[i] = CreateWindowExW(
                    WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW |
                    WS_EX_TOPMOST | WS_EX_NOACTIVATE,
                    L"Volume3Highlight", L"", WS_POPUP,
                    zones[i].x, zones[i].y, zones[i].w, zones[i].h,
                    NULL, NULL, inst, NULL);
                if (g_highlight_wnds[i])
                    SetLayeredWindowAttributes(g_highlight_wnds[i], 0, 160, LWA_ALPHA);
            }
            if (g_highlight_wnds[i]) {
                SetWindowPos(g_highlight_wnds[i], HWND_TOPMOST, zones[i].x, zones[i].y,
                             zones[i].w, zones[i].h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
                InvalidateRect(g_highlight_wnds[i], NULL, TRUE);
            }
        } else if (g_highlight_wnds[i]) {
            ShowWindow(g_highlight_wnds[i], SW_HIDE);
        }
    }
}

/* ---------------- tray + host window ---------------- */

static void show_tray_menu(HWND hwnd) {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, EV_TRAY_SETTINGS, L"Open Settings...");
    AppendMenuW(menu, MF_STRING | (g_highlight ? MF_CHECKED : 0),
                EV_TRAY_HIGHLIGHT, L"Show Area Highlight (Ctrl+Alt+V)");
    AppendMenuW(menu, MF_STRING, EV_TRAY_TOGGLE_ZONES, L"Enable / Disable Scroll Areas");
    AppendMenuW(menu, MF_STRING, EV_TRAY_TEST_OSD, L"Test OSD Popup");
    AppendMenuW(menu, MF_STRING, EV_TRAY_PANIC,
                g_panic ? L"Resume Mouse Hooks" : L"Emergency Stop Hooks (Ctrl+Alt+Shift+Esc)");
    AppendMenuW(menu, MF_SEPARATOR, 0, NULL);
    AppendMenuW(menu, MF_STRING, EV_TRAY_QUIT, L"Quit Volume 3");
    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    UINT cmd = TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_RETURNCMD, pt.x, pt.y, 0, hwnd, NULL);
    DestroyMenu(menu);
    if (cmd == EV_TRAY_SETTINGS) PostMessageW(hwnd, WM_APP_SETTINGS, 0, 0);
    else if (cmd) queue_event(cmd, 0, 0, 0);
}

static LRESULT CALLBACK host_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_APP_TRAY:
        if (lp == WM_RBUTTONUP) show_tray_menu(hwnd);
        else if (lp == WM_LBUTTONDBLCLK) PostMessageW(hwnd, WM_APP_SETTINGS, 0, 0);
        return 0;
    case WM_HOTKEY:
        if (wp == HK_HIGHLIGHT) queue_event(EV_HOTKEY_HIGHLIGHT, 0, 0, 0);
        else if (wp == HK_PANIC) queue_event(EV_HOTKEY_PANIC, 0, 0, 0);
        return 0;
    case WM_APP_OSD_SHOW:
        if (g_osd_wnd) {
            lock();
            LONG x = g_osd.x, y = g_osd.y, w = g_osd.w, h = g_osd.h;
            int dur = g_osd.duration_ms;
            unlock();
            SetWindowPos(g_osd_wnd, HWND_TOPMOST, x, y, w, h,
                         SWP_NOACTIVATE | SWP_SHOWWINDOW);
            /* True rounded corners: clip the window itself, not just paint. */
            lock();
            int theme = g_osd.theme;
            unlock();
            int radius = (int)g_osd_radius;
            HRGN rgn;
            if (theme == 9 || theme == 16)
                rgn = CreateEllipticRgn(0, 0, w + 1, h + 1);
            else {
                if (theme == 12 || theme == 5) radius = h / 2;
                if (radius < 0) radius = 0;
                if (radius > h / 2) radius = h / 2;
                rgn = CreateRoundRectRgn(0, 0, w + 1, h + 1, radius * 2, radius * 2);
            }
            SetWindowRgn(g_osd_wnd, rgn, TRUE);
            InvalidateRect(g_osd_wnd, NULL, TRUE);
            KillTimer(g_osd_wnd, TIMER_OSD_HIDE);
            SetTimer(g_osd_wnd, TIMER_OSD_HIDE, (UINT)dur, NULL);
        }
        return 0;
    case WM_APP_HIGHLIGHT:
        sync_highlight_windows(GetModuleHandleW(NULL));
        return 0;
    case WM_APP_SETTINGS:
        open_settings_window();
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static DWORD WINAPI host_thread(void *unused) {
    (void)unused;
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    HINSTANCE inst = GetModuleHandleW(NULL);

    WNDCLASSW wc = {0};
    wc.lpfnWndProc = host_proc;
    wc.hInstance = inst;
    wc.lpszClassName = L"Volume3BloodHost";
    RegisterClassW(&wc);
    wc.lpfnWndProc = osd_proc;
    wc.lpszClassName = L"Volume3BloodOsd";
    RegisterClassW(&wc);
    wc.lpfnWndProc = highlight_proc;
    wc.lpszClassName = L"Volume3Highlight";
    RegisterClassW(&wc);

    g_host_wnd = CreateWindowExW(0, L"Volume3BloodHost", L"Volume 3", WS_POPUP,
                                 0, 0, 0, 0, NULL, NULL, inst, NULL);
    g_osd_wnd = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_TOPMOST | WS_EX_NOACTIVATE,
        L"Volume3BloodOsd", L"Volume 3 OSD", WS_POPUP, 0, 0, 320, 96, NULL, NULL, inst, NULL);
    if (g_osd_wnd) SetLayeredWindowAttributes(g_osd_wnd, 0, 242, LWA_ALPHA);

    memset(&g_nid, 0, sizeof(g_nid));
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = g_host_wnd;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = WM_APP_TRAY;
    g_nid.hIcon = LoadIconW(NULL, MAKEINTRESOURCEW(32512));
    wcscpy(g_nid.szTip, L"Volume 3");
    Shell_NotifyIconW(NIM_ADD, &g_nid);

    RegisterHotKey(g_host_wnd, HK_HIGHLIGHT, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'V');
    RegisterHotKey(g_host_wnd, HK_PANIC, MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT, VK_ESCAPE);
    g_hook = SetWindowsHookExW(WH_MOUSE_LL, mouse_proc, inst, 0);

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_hook) UnhookWindowsHookEx(g_hook);
    g_hook = NULL;
    UnregisterHotKey(g_host_wnd, HK_HIGHLIGHT);
    UnregisterHotKey(g_host_wnd, HK_PANIC);
    Shell_NotifyIconW(NIM_DELETE, &g_nid);
    CoUninitialize();
    return 0;
}

/* 1 = started, 0 = failed, -1 = another copy is already running. */
int64_t v3_host_start(void) {
    if (!g_lock_ready) { InitializeCriticalSection(&g_lock); g_lock_ready = 1; }
    if (g_running) return 1;
    g_mutex = CreateMutexW(NULL, TRUE, L"Volume3BloodSingleInstance");
    if (g_mutex && GetLastError() == ERROR_ALREADY_EXISTS) return -1;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    g_thread = CreateThread(NULL, 0, host_thread, NULL, 0, &g_thread_id);
    if (!g_thread) return 0;
    for (int i = 0; i < 200 && !g_host_wnd; i++) Sleep(5);
    InterlockedExchange(&g_running, 1);
    return g_host_wnd ? 1 : 0;
}

void v3_host_stop(void) {
    if (g_host_wnd) PostMessageW(g_host_wnd, WM_CLOSE, 0, 0);
    if (g_thread) {
        WaitForSingleObject(g_thread, 3000);
        CloseHandle(g_thread);
        g_thread = NULL;
    }
    InterlockedExchange(&g_running, 0);
    g_host_wnd = NULL;
    g_osd_wnd = NULL;
}

void v3_tray_tooltip(const uint8_t *text, size_t n) {
    if (!g_host_wnd || !text) return;
    utf8_to_wide(text, n, g_nid.szTip, 128);
    g_nid.uFlags = NIF_TIP;
    Shell_NotifyIconW(NIM_MODIFY, &g_nid);
}

/* ---------------- autostart / config path / open ---------------- */

static const wchar_t *RUN_KEY = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";

int64_t v3_is_autostart(void) {
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_READ, &key) != ERROR_SUCCESS)
        return 0;
    DWORD size = 0;
    LONG r = RegQueryValueExW(key, L"Volume 3", NULL, NULL, NULL, &size);
    RegCloseKey(key);
    return r == ERROR_SUCCESS && size > 2;
}

int64_t v3_set_autostart(int64_t on) {
    HKEY key;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, RUN_KEY, 0, KEY_WRITE, &key) != ERROR_SUCCESS)
        return 0;
    LONG r;
    if (on) {
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(NULL, exe, MAX_PATH);
        wchar_t cmd[MAX_PATH + 32];
        _snwprintf(cmd, MAX_PATH + 32, L"\"%s\" --minimized", exe);
        r = RegSetValueExW(key, L"Volume 3", 0, REG_SZ,
                           (const BYTE *)cmd, (DWORD)(wcslen(cmd) + 1) * sizeof(wchar_t));
    } else {
        r = RegDeleteValueW(key, L"Volume 3");
        if (r == ERROR_FILE_NOT_FOUND) r = ERROR_SUCCESS;
    }
    RegCloseKey(key);
    return r == ERROR_SUCCESS;
}

int64_t v3_open_path(const uint8_t *path, size_t n) {
    wchar_t wide[MAX_PATH];
    if (!path || n == 0) return 0;
    utf8_to_wide(path, n, wide, MAX_PATH);
    return (INT_PTR)ShellExecuteW(NULL, L"open", wide, NULL, NULL, SW_SHOWNORMAL) > 32;
}

/* %APPDATA%\Volume 3\volume3.ini as UTF-8; creates the folder. */
int64_t v3_config_path(uint8_t *out, size_t n) {
    if (!out || n == 0) return 0;
    wchar_t *appdata = NULL;
    wchar_t dir[MAX_PATH];
    if (FAILED(SHGetKnownFolderPath(&FOLDERID_RoamingAppData, 0, NULL, &appdata)) || !appdata)
        return 0;
    _snwprintf(dir, MAX_PATH, L"%s\\Volume 3", appdata);
    CoTaskMemFree(appdata);
    CreateDirectoryW(dir, NULL);
    wchar_t path[MAX_PATH];
    _snwprintf(path, MAX_PATH, L"%s\\volume3.ini", dir);
    int len = WideCharToMultiByte(CP_UTF8, 0, path, -1, (char *)out, (int)n, NULL, NULL);
    return len > 0 ? len - 1 : 0;
}


/* ---------------- settings window ----------------
 * Full settings UI like the C++ app: left navigation with Quick Setup,
 * Scroll Areas, Volume Popup, OSD Gallery, Audio Mixer and Advanced.
 * The window edits volume3.ini (the shared state with Blood); every
 * change saves the ini, syncs the hook zones/guard/highlight at once,
 * and queues EV_SETTINGS_SAVED so Blood reloads its settings.
 */

typedef struct {
    wchar_t id[64];
    wchar_t name[128];
    int edge; /* 0 bottom 1 top 2 left 3 right */
    int x, y, w, h;
    int enabled, show_highlight;
    int target_kind; /* 0 master 1 mic 2 app 3 app under cursor */
    wchar_t target_app[128];
    int step, acceleration, invert, middle_mute;
    double min_volume, max_volume, soft_start;
} ZoneC;

typedef struct {
    int start_at_login, disable_fullscreen, allow_fullscreen_video;
    int osd_enabled, osd_duration, osd_position, osd_theme;
    unsigned osd_accent;
    int osd_hide_fs, osd_show_pct, osd_show_target;
    int osd_radius;
    int night_enabled, night_start, night_end;
    double night_max;
    ZoneC zones[MAX_ZONES];
    int zone_count;
} SettingsC;

static SettingsC g_cfg;
static int g_cfg_loaded = 0;
static HWND g_settings_wnd = NULL;
static int g_tab = 0;
static int g_sel_zone = 0;
static int g_refreshing = 0;
static int g_gallery_pct = 68;
static int g_gallery_muted = 0;
static wchar_t g_app_names[64][128];
static int g_app_count = 0;
static HFONT g_font = NULL, g_font_bold = NULL, g_font_title = NULL;

static const wchar_t *THEME_NAMES[24] = {
    L"Modern Dark Fluent", L"Volume2 Classic Bar", L"Volume2 Vertical Tower",
    L"Windows 11 Flyout", L"Windows 10 Metro", L"Minimal Compact Pill",
    L"Neon Cyan HUD", L"Glass Blue", L"Amber Studio LED", L"Web3 Cyber Orb",
    L"Aurora Mesh Glass", L"Spectrum Equalizer", L"Dynamic Island Pill",
    L"Cyberpunk Terminal", L"Dot Matrix Mono", L"Plasma Wave HUD",
    L"Cyber Radar Dial", L"Synthwave Sunset", L"Floating Mini Arc",
    L"Holo Prism Bar", L"Matrix Rain HUD", L"Frosted Light Glass",
    L"Stealth Carbon Blade", L"8-Bit Pixel Meter"
};
static const wchar_t *POSITION_NAMES[8] = {
    L"Top Center", L"Top Left", L"Top Right", L"Bottom Center",
    L"Bottom Left", L"Bottom Right", L"Screen Center", L"Near Mouse Cursor"
};
static const wchar_t *TARGET_NAMES[4] = {
    L"All Computer Sound (Master)", L"Microphone", L"Specific App", L"App Under Mouse"
};
/* ini target order differs: master, mic, app, app_under_cursor (same as above) */

static void cfg_defaults(void) {
    memset(&g_cfg, 0, sizeof(g_cfg));
    g_cfg.start_at_login = 1;
    g_cfg.disable_fullscreen = 1;
    g_cfg.allow_fullscreen_video = 1;
    g_cfg.osd_enabled = 1;
    g_cfg.osd_duration = 1200;
    g_cfg.osd_position = 0;
    g_cfg.osd_theme = 0;
    g_cfg.osd_accent = 0x38BDF8;
    g_cfg.osd_hide_fs = 1;
    g_cfg.osd_show_pct = 1;
    g_cfg.osd_show_target = 1;
    g_cfg.osd_radius = 18;
    g_cfg.night_enabled = 0;
    g_cfg.night_start = 22;
    g_cfg.night_end = 7;
    g_cfg.night_max = 0.30;
    int64_t scr[5] = {0, 0, 1920, 1080, 1000};
    v3_screen(scr, 5);
    ZoneC *z = &g_cfg.zones[0];
    wcscpy(z->id, L"zone-1");
    wcscpy(z->name, L"Windows Taskbar");
    z->edge = 0;
    z->w = (int)scr[2];
    z->h = 48;
    z->x = (int)scr[0];
    z->y = (int)(scr[1] + scr[3] - 48);
    z->enabled = 1;
    z->target_kind = 0;
    z->step = 2;
    z->min_volume = 0.0;
    z->max_volume = 1.0;
    g_cfg.zone_count = 1;
}

static void zone_realign(ZoneC *z) {
    int64_t scr[5] = {0, 0, 1920, 1080, 1000};
    v3_screen(scr, 5);
    int sw = (int)scr[2], sh = (int)scr[3];
    if (z->w < 16) z->w = 16;
    if (z->w > sw) z->w = sw;
    if (z->h < 16) z->h = 16;
    if (z->h > sh) z->h = sh;
    switch (z->edge) {
    case 1: z->x = (int)scr[0] + (sw - z->w) / 2; z->y = (int)scr[1]; break;
    case 2: z->x = (int)scr[0]; z->y = (int)scr[1] + (sh - z->h) / 2; break;
    case 3: z->x = (int)scr[0] + sw - z->w; z->y = (int)scr[1] + (sh - z->h) / 2; break;
    default: z->x = (int)scr[0] + (sw - z->w) / 2; z->y = (int)scr[1] + sh - z->h; break;
    }
}

static void cfg_path_w(wchar_t *out, int cap) {
    uint8_t buf[MAX_PATH];
    int64_t len = v3_config_path(buf, sizeof(buf));
    if (len > 0) utf8_to_wide(buf, (size_t)len, out, cap);
    else wcsncpy(out, L"volume3.ini", cap - 1);
}

static int parse_bool_w(const wchar_t *v, int fallback) {
    if (!wcscmp(v, L"1") || !_wcsicmp(v, L"true")) return 1;
    if (!wcscmp(v, L"0") || !_wcsicmp(v, L"false")) return 0;
    return fallback;
}

static void cfg_load(void) {
    cfg_defaults();
    wchar_t path[MAX_PATH];
    cfg_path_w(path, MAX_PATH);
    FILE *f = _wfopen(path, L"rb");
    if (!f) { g_cfg_loaded = 1; return; }
    char *data = NULL;
    long size = 0;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size > 0 && size < 1024 * 1024) {
        data = (char *)malloc(size + 1);
        if (data) {
            size = (long)fread(data, 1, size, f);
            data[size] = 0;
        }
    }
    fclose(f);
    if (!data) { g_cfg_loaded = 1; return; }
    wchar_t *wide = (wchar_t *)malloc((size + 1) * sizeof(wchar_t));
    if (!wide) { free(data); g_cfg_loaded = 1; return; }
    MultiByteToWideChar(CP_UTF8, 0, data, -1, wide, (int)size + 1);
    free(data);

    int parsed_zones = 0;
    wchar_t section[64] = L"";
    int cur_zone = -1;
    wchar_t *ctx = NULL;
    for (wchar_t *line = wcstok(wide, L"\r\n", &ctx); line;
         line = wcstok(NULL, L"\r\n", &ctx)) {
        while (*line == L' ' || *line == L'\t') line++;
        if (!*line || *line == L'#' || *line == L';') continue;
        size_t llen = wcslen(line);
        if (line[0] == L'[' && llen > 1 && line[llen - 1] == L']') {
            line[llen - 1] = 0;
            wcsncpy(section, line + 1, 63);
            section[63] = 0;
            if (!wcsncmp(section, L"zone.", 5)) {
                cur_zone = _wtoi(section + 5);
                if (cur_zone < 0 || cur_zone >= MAX_ZONES) cur_zone = -1;
                else if (cur_zone + 1 > parsed_zones) parsed_zones = cur_zone + 1;
            } else cur_zone = -1;
            continue;
        }
        wchar_t *eq = wcschr(line, L'=');
        if (!eq) continue;
        *eq = 0;
        wchar_t *key = line;
        wchar_t *val = eq + 1;
        while (*val == L' ' || *val == L'\t') val++;
        if (!wcscmp(section, L"general")) {
            if (!wcscmp(key, L"start_at_login")) g_cfg.start_at_login = parse_bool_w(val, 1);
            else if (!wcscmp(key, L"disable_in_fullscreen")) g_cfg.disable_fullscreen = parse_bool_w(val, 1);
            else if (!wcscmp(key, L"allow_fullscreen_video")) g_cfg.allow_fullscreen_video = parse_bool_w(val, 1);
        } else if (!wcscmp(section, L"osd")) {
            if (!wcscmp(key, L"enabled")) g_cfg.osd_enabled = parse_bool_w(val, 1);
            else if (!wcscmp(key, L"duration_ms")) g_cfg.osd_duration = _wtoi(val);
            else if (!wcscmp(key, L"position")) g_cfg.osd_position = _wtoi(val);
            else if (!wcscmp(key, L"theme")) g_cfg.osd_theme = _wtoi(val);
            else if (!wcscmp(key, L"accent_rgb")) g_cfg.osd_accent = (unsigned)wcstoul(val, NULL, 10);
            else if (!wcscmp(key, L"hide_in_fullscreen")) g_cfg.osd_hide_fs = parse_bool_w(val, 1);
            else if (!wcscmp(key, L"show_percentage")) g_cfg.osd_show_pct = parse_bool_w(val, 1);
            else if (!wcscmp(key, L"show_target")) g_cfg.osd_show_target = parse_bool_w(val, 1);
            else if (!wcscmp(key, L"corner_radius")) g_cfg.osd_radius = _wtoi(val);
        } else if (!wcscmp(section, L"night")) {
            if (!wcscmp(key, L"enabled")) g_cfg.night_enabled = parse_bool_w(val, 0);
            else if (!wcscmp(key, L"start_hour")) g_cfg.night_start = _wtoi(val);
            else if (!wcscmp(key, L"end_hour")) g_cfg.night_end = _wtoi(val);
            else if (!wcscmp(key, L"max_volume")) g_cfg.night_max = wcstod(val, NULL);
        } else if (cur_zone >= 0) {
            ZoneC *z = &g_cfg.zones[cur_zone];
            if (!wcscmp(key, L"id")) wcsncpy(z->id, val, 63);
            else if (!wcscmp(key, L"name")) wcsncpy(z->name, val, 127);
            else if (!wcscmp(key, L"edge"))
                z->edge = !wcscmp(val, L"top") ? 1 : !wcscmp(val, L"left") ? 2 :
                          !wcscmp(val, L"right") ? 3 : 0;
            else if (!wcscmp(key, L"x")) z->x = _wtoi(val);
            else if (!wcscmp(key, L"y")) z->y = _wtoi(val);
            else if (!wcscmp(key, L"w")) z->w = _wtoi(val);
            else if (!wcscmp(key, L"h")) z->h = _wtoi(val);
            else if (!wcscmp(key, L"enabled")) z->enabled = parse_bool_w(val, 1);
            else if (!wcscmp(key, L"show_highlight")) z->show_highlight = parse_bool_w(val, 0);
            else if (!wcscmp(key, L"target_kind"))
                z->target_kind = !wcscmp(val, L"mic") ? 1 : !wcscmp(val, L"app") ? 2 :
                                 !wcscmp(val, L"app_under_cursor") ? 3 : 0;
            else if (!wcscmp(key, L"target_app")) wcsncpy(z->target_app, val, 127);
            else if (!wcscmp(key, L"step")) z->step = _wtoi(val);
            else if (!wcscmp(key, L"acceleration")) z->acceleration = parse_bool_w(val, 0);
            else if (!wcscmp(key, L"invert")) z->invert = parse_bool_w(val, 0);
            else if (!wcscmp(key, L"middle_click_mute")) z->middle_mute = parse_bool_w(val, 0);
            else if (!wcscmp(key, L"min_volume")) z->min_volume = wcstod(val, NULL);
            else if (!wcscmp(key, L"max_volume")) z->max_volume = wcstod(val, NULL);
            else if (!wcscmp(key, L"soft_start_limit")) z->soft_start = wcstod(val, NULL);
        }
    }
    free(wide);
    if (parsed_zones > 0) {
        g_cfg.zone_count = parsed_zones;
        for (int i = 0; i < parsed_zones; i++) {
            ZoneC *z = &g_cfg.zones[i];
            if (!z->id[0]) _snwprintf(z->id, 64, L"zone-%d", i + 1);
            if (!z->name[0]) wcscpy(z->name, L"Scroll Area");
            if (z->step < 1) z->step = 2;
            if (z->max_volume <= 0) z->max_volume = 1.0;
            zone_realign(z);
        }
    }
    if (g_cfg.osd_theme < 0 || g_cfg.osd_theme > 23) g_cfg.osd_theme = 0;
    if (g_cfg.osd_position < 0 || g_cfg.osd_position > 7) g_cfg.osd_position = 0;
    if (g_cfg.osd_duration < 300) g_cfg.osd_duration = 300;
    if (g_cfg.osd_duration > 6000) g_cfg.osd_duration = 6000;
    g_cfg_loaded = 1;
}

static const wchar_t *edge_name(int edge) {
    return edge == 1 ? L"top" : edge == 2 ? L"left" : edge == 3 ? L"right" : L"bottom";
}
static const wchar_t *target_name(int kind) {
    return kind == 1 ? L"mic" : kind == 2 ? L"app" :
           kind == 3 ? L"app_under_cursor" : L"master";
}

static void cfg_save(void) {
    wchar_t path[MAX_PATH];
    cfg_path_w(path, MAX_PATH);
    FILE *f = _wfopen(path, L"wb");
    if (!f) return;
    /* Build wide text, write UTF-8 to match the Blood/C++ ini. */
    wchar_t *buf = (wchar_t *)malloc(65536 * sizeof(wchar_t));
    if (!buf) { fclose(f); return; }
    int n = 0;
    n += _snwprintf(buf + n, 65536 - n,
        L"[general]\nstart_at_login=%d\ndisable_in_fullscreen=%d\nallow_fullscreen_video=%d\n\n"
        L"[osd]\nenabled=%d\nduration_ms=%d\nposition=%d\ntheme=%d\naccent_rgb=%u\n"
        L"hide_in_fullscreen=%d\nshow_percentage=%d\nshow_target=%d\ncorner_radius=%d\n\n"
        L"[night]\nenabled=%d\nstart_hour=%d\nend_hour=%d\nmax_volume=%g\n\n"
        L"[zones]\ncount=%d\n",
        g_cfg.start_at_login, g_cfg.disable_fullscreen, g_cfg.allow_fullscreen_video,
        g_cfg.osd_enabled, g_cfg.osd_duration, g_cfg.osd_position, g_cfg.osd_theme,
        g_cfg.osd_accent, g_cfg.osd_hide_fs, g_cfg.osd_show_pct, g_cfg.osd_show_target, g_cfg.osd_radius,
        g_cfg.night_enabled, g_cfg.night_start, g_cfg.night_end, g_cfg.night_max,
        g_cfg.zone_count);
    for (int i = 0; i < g_cfg.zone_count; i++) {
        ZoneC *z = &g_cfg.zones[i];
        zone_realign(z);
        n += _snwprintf(buf + n, 65536 - n,
            L"\n[zone.%d]\nid=%s\nname=%s\nedge=%s\nx=%d\ny=%d\nw=%d\nh=%d\n"
            L"enabled=%d\nshow_highlight=%d\ntarget_kind=%s\ntarget_app=%s\nstep=%d\n"
            L"acceleration=%d\ninvert=%d\nmiddle_click_mute=%d\n"
            L"min_volume=%g\nmax_volume=%g\nsoft_start_limit=%g\n",
            i, z->id, z->name, edge_name(z->edge), z->x, z->y, z->w, z->h,
            z->enabled, z->show_highlight, target_name(z->target_kind), z->target_app,
            z->step, z->acceleration, z->invert, z->middle_mute,
            z->min_volume, z->max_volume, z->soft_start);
    }
    int bytes = WideCharToMultiByte(CP_UTF8, 0, buf, n, NULL, 0, NULL, NULL);
    char *utf8 = (char *)malloc(bytes + 1);
    if (utf8) {
        WideCharToMultiByte(CP_UTF8, 0, buf, n, utf8, bytes, NULL, NULL);
        fwrite(utf8, 1, bytes, f);
        free(utf8);
    }
    free(buf);
    fclose(f);
}

/* Save + sync hook state immediately + tell Blood to reload. */
static void cfg_apply(void) {
    cfg_save();
    v3_clear_zones();
    int any_highlight = 0;
    for (int i = 0; i < g_cfg.zone_count; i++) {
        ZoneC *z = &g_cfg.zones[i];
        v3_set_zone(i, z->x, z->y, z->w, z->h, z->enabled, z->middle_mute);
        if (z->show_highlight) any_highlight = 1;
    }
    v3_set_highlight(any_highlight);
    v3_set_guard(g_panic, g_cfg.disable_fullscreen, g_cfg.allow_fullscreen_video);
    InterlockedExchange(&g_osd_radius, g_cfg.osd_radius);
    v3_set_autostart(g_cfg.start_at_login);
    queue_event(EV_SETTINGS_SAVED, 0, 0, 0);
}

void v3_open_settings(void) {
    if (g_host_wnd) PostMessageW(g_host_wnd, WM_APP_SETTINGS, 0, 0);
}

/* ---- settings controls ---- */
enum {
    ID_NAV0 = 100, /* 100..105 */
    ID_HDR_SLIDER, ID_HDR_MUTE, ID_HDR_PCT, ID_HDR_POPUP, ID_HDR_STATUS,
    ID_Q_EDGE0, /* 4 edge buttons */
    ID_Q_ENABLE = 120, ID_Q_HIGHLIGHT, ID_Q_AUTOSTART, ID_Q_OSD,
    ID_Z_COMBO, ID_Z_ADD, ID_Z_DEL, ID_Z_NAME, ID_Z_ACTIVE, ID_Z_HIGHLIGHT,
    ID_Z_EDGE0, /* 4 radios */
    ID_Z_H_SLIDER = 140, ID_Z_H_EDIT, ID_Z_H_APPLY,
    ID_Z_H_CHIP0, /* 4 chips */
    ID_Z_W_SLIDER = 150, ID_Z_W_EDIT, ID_Z_W_APPLY,
    ID_Z_W_CHIP0, /* 4 chips */
    ID_Z_TARGET = 160, ID_Z_APP, ID_Z_STEP_SLIDER, ID_Z_STEP_LBL,
    ID_Z_MIDMUTE, ID_Z_INVERT,
    ID_O_ENABLE, ID_O_TEST, ID_O_THEME, ID_O_POSITION,
    ID_O_ACCENT0, /* 6 accents */
    ID_O_DUR_SLIDER = 180, ID_O_DUR_LBL, ID_O_HIDE_FS, ID_O_SHOW_TARGET, ID_O_SHOW_PCT,
    ID_G_SLIDER, ID_G_PCT, ID_G_MUTE, ID_G_POP, ID_G_LIST,
    ID_M_REFRESH, ID_M_MASTER_SLIDER, ID_M_MASTER_MUTE, ID_M_MASTER_PCT,
    ID_M_MIC_SLIDER, ID_M_MIC_MUTE, ID_M_MIC_PCT,
    ID_M_APP_COMBO, ID_M_APP_ASSIGN, ID_M_APP_SLIDER, ID_M_APP_MUTE, ID_M_APP_PCT,
    ID_A_MIN_SLIDER, ID_A_MIN_PCT, ID_A_MAX_SLIDER, ID_A_MAX_PCT,
    ID_A_SOFT_COMBO, ID_A_ACCEL, ID_A_NIGHT, ID_A_NIGHT_START, ID_A_NIGHT_END,
    ID_A_NIGHT_APPLY, ID_A_NIGHT_CAP_SLIDER, ID_A_NIGHT_CAP_PCT,
    ID_A_FS_PAUSE, ID_A_FS_VIDEO, ID_A_OPEN_FOLDER, ID_A_PANIC, ID_A_RESET, ID_A_RAM,
    ID_SAVE_CLOSE,
    ID_PRESET0, /* 5 preset buttons */
    ID_O_RADIUS_SLIDER = 320, ID_O_RADIUS_LBL, ID_O_CUSTOM_ACCENT,
    ID_O_PREVIEW_SLIDER, ID_O_PREVIEW_PCT,
    ID_A_EXPORT, ID_A_IMPORT, ID_M_DEVICE_LBL, ID_Q_TEST_LBL
};

typedef struct { HWND hwnd; int tab; int id; } Ctrl;
static Ctrl g_ctrls[320];
static HWND g_preview_wnds[2] = {NULL, NULL};
static void invalidate_previews(void) {
    for (int i = 0; i < 2; i++)
        if (g_preview_wnds[i])
            InvalidateRect(g_preview_wnds[i], NULL, TRUE);
}
static int g_ctrl_count = 0;

static HWND ctrl_by_id(int id) {
    for (int i = 0; i < g_ctrl_count; i++)
        if (g_ctrls[i].id == id) return g_ctrls[i].hwnd;
    return NULL;
}

static HWND add_ctrl(int tab, const wchar_t *cls, const wchar_t *text, DWORD style,
                     int x, int y, int w, int h, int id) {
    HWND hwnd = CreateWindowExW(0, cls, text,
        WS_CHILD | WS_VISIBLE | style, x, y, w, h,
        g_settings_wnd, (HMENU)(INT_PTR)id, GetModuleHandleW(NULL), NULL);
    if (hwnd) {
        SendMessageW(hwnd, WM_SETFONT, (WPARAM)g_font, TRUE);
        if (g_ctrl_count < 320) {
            g_ctrls[g_ctrl_count].hwnd = hwnd;
            g_ctrls[g_ctrl_count].tab = tab;
            g_ctrls[g_ctrl_count].id = id;
            g_ctrl_count++;
        }
    }
    return hwnd;
}
static HWND add_label(int tab, const wchar_t *text, int x, int y, int w, int id) {
    return add_ctrl(tab, L"STATIC", text, SS_LEFT, x, y, w, 20, id);
}
static HWND add_btn(int tab, const wchar_t *text, int x, int y, int w, int h, int id) {
    return add_ctrl(tab, L"BUTTON", text, BS_OWNERDRAW, x, y, w, h, id);
}
static HWND add_check(int tab, const wchar_t *text, int x, int y, int w, int id) {
    return add_ctrl(tab, L"BUTTON", text, BS_AUTOCHECKBOX, x, y, w, 24, id);
}
static HWND add_slider(int tab, int x, int y, int w, int id, int lo, int hi) {
    HWND hwnd = add_ctrl(tab, TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS,
                         x, y, w, 28, id);
    if (hwnd) SendMessageW(hwnd, TBM_SETRANGE, TRUE, MAKELPARAM(lo, hi));
    return hwnd;
}
static HWND add_combo(int tab, int x, int y, int w, int id) {
    return add_ctrl(tab, L"COMBOBOX", L"",
                    CBS_DROPDOWNLIST | WS_VSCROLL, x, y, w, 240, id);
}
static HWND add_edit(int tab, int x, int y, int w, int id, int number) {
    return add_ctrl(tab, L"EDIT", L"",
                    WS_BORDER | ES_AUTOHSCROLL | (number ? ES_NUMBER : 0),
                    x, y, w, 24, id);
}
static void combo_fill(int id, const wchar_t **items, int count) {
    HWND hwnd = ctrl_by_id(id);
    if (!hwnd) return;
    SendMessageW(hwnd, CB_RESETCONTENT, 0, 0);
    for (int i = 0; i < count; i++)
        SendMessageW(hwnd, CB_ADDSTRING, 0, (LPARAM)items[i]);
}
static int check_get(int id) {
    HWND hwnd = ctrl_by_id(id);
    return hwnd && SendMessageW(hwnd, BM_GETCHECK, 0, 0) == BST_CHECKED;
}
static void check_set(int id, int on) {
    HWND hwnd = ctrl_by_id(id);
    if (hwnd) SendMessageW(hwnd, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
}
static int slider_get(int id) {
    HWND hwnd = ctrl_by_id(id);
    return hwnd ? (int)SendMessageW(hwnd, TBM_GETPOS, 0, 0) : 0;
}
static void slider_set(int id, int v) {
    HWND hwnd = ctrl_by_id(id);
    if (hwnd) SendMessageW(hwnd, TBM_SETPOS, TRUE, v);
}
static int combo_get(int id) {
    HWND hwnd = ctrl_by_id(id);
    int v = hwnd ? (int)SendMessageW(hwnd, CB_GETCURSEL, 0, 0) : 0;
    return v < 0 ? 0 : v;
}
static void combo_set(int id, int v) {
    HWND hwnd = ctrl_by_id(id);
    if (hwnd) SendMessageW(hwnd, CB_SETCURSEL, v, 0);
}
static void label_set(int id, const wchar_t *text) {
    HWND hwnd = ctrl_by_id(id);
    if (hwnd) SetWindowTextW(hwnd, text);
}
static void pct_label(int id, int pct) {
    wchar_t buf[32];
    _snwprintf(buf, 32, L"%d%%", pct);
    label_set(id, buf);
}
static void edit_set_int(int id, int v) {
    wchar_t buf[32];
    _snwprintf(buf, 32, L"%d", v);
    label_set(id, buf);
}
static int edit_get_int(int id, int fallback) {
    HWND hwnd = ctrl_by_id(id);
    wchar_t buf[64] = L"";
    if (hwnd) GetWindowTextW(hwnd, buf, 64);
    return buf[0] ? _wtoi(buf) : fallback;
}
static ZoneC *sel_zone(void) {
    if (g_sel_zone < 0 || g_sel_zone >= g_cfg.zone_count) g_sel_zone = 0;
    return &g_cfg.zones[g_sel_zone];
}

static void refresh_apps(void) {
    CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    g_app_count = 0;
    IMMDevice *dev = default_device(0);
    if (!dev) return;
    IAudioSessionManager2 *mgr = NULL;
    IMMDevice_Activate(dev, &IID_IAudioSessionManager2, CLSCTX_ALL, NULL, (void **)&mgr);
    IMMDevice_Release(dev);
    if (!mgr) return;
    IAudioSessionEnumerator *sessions = NULL;
    IAudioSessionManager2_GetSessionEnumerator(mgr, &sessions);
    IAudioSessionManager2_Release(mgr);
    if (!sessions) return;
    int count = 0;
    IAudioSessionEnumerator_GetCount(sessions, &count);
    for (int i = 0; i < count && g_app_count < 64; i++) {
        IAudioSessionControl *ctl = NULL;
        if (FAILED(IAudioSessionEnumerator_GetSession(sessions, i, &ctl)) || !ctl)
            continue;
        IAudioSessionControl2 *ctl2 = NULL;
        IAudioSessionControl_QueryInterface(ctl, &IID_IAudioSessionControl2, (void **)&ctl2);
        DWORD pid = 0;
        if (ctl2) {
            IAudioSessionControl2_GetProcessId(ctl2, &pid);
            IAudioSessionControl2_Release(ctl2);
        }
        IAudioSessionControl_Release(ctl);
        if (!pid) continue;
        HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!proc) continue;
        wchar_t path[MAX_PATH];
        DWORD len = MAX_PATH;
        if (QueryFullProcessImageNameW(proc, 0, path, &len)) {
            const wchar_t *base = wcsrchr(path, L'\\');
            base = base ? base + 1 : path;
            int dup = 0;
            for (int j = 0; j < g_app_count; j++)
                if (!_wcsicmp(g_app_names[j], base)) dup = 1;
            if (!dup) {
                wcsncpy(g_app_names[g_app_count], base, 127);
                g_app_count++;
            }
        }
        CloseHandle(proc);
    }
    IAudioSessionEnumerator_Release(sessions);
    HWND combo = ctrl_by_id(ID_M_APP_COMBO);
    if (combo) {
        SendMessageW(combo, CB_RESETCONTENT, 0, 0);
        for (int i = 0; i < g_app_count; i++)
            SendMessageW(combo, CB_ADDSTRING, 0, (LPARAM)g_app_names[i]);
        if (g_app_count) SendMessageW(combo, CB_SETCURSEL, 0, 0);
    }
}

static void refresh_mixer(void) {
    double master = v3_get_volume(0, NULL, 0);
    double mic = v3_get_volume(1, NULL, 0);
    if (master >= 0) {
        slider_set(ID_HDR_SLIDER, (int)(master * 100 + 0.5));
        slider_set(ID_M_MASTER_SLIDER, (int)(master * 100 + 0.5));
        pct_label(ID_HDR_PCT, (int)(master * 100 + 0.5));
        pct_label(ID_M_MASTER_PCT, (int)(master * 100 + 0.5));
    }
    if (mic >= 0) {
        slider_set(ID_M_MIC_SLIDER, (int)(mic * 100 + 0.5));
        pct_label(ID_M_MIC_PCT, (int)(mic * 100 + 0.5));
    }
    label_set(ID_HDR_MUTE, v3_get_muted(0, NULL, 0) ? L"Unmute" : L"Mute");
    label_set(ID_M_MASTER_MUTE, v3_get_muted(0, NULL, 0) ? L"Unmute" : L"Mute");
    label_set(ID_M_MIC_MUTE, v3_get_muted(1, NULL, 0) ? L"Unmute" : L"Mute");
    int app_idx = combo_get(ID_M_APP_COMBO);
    if (app_idx < g_app_count) {
        uint8_t app_utf8[256];
        int n = WideCharToMultiByte(CP_UTF8, 0, g_app_names[app_idx], -1,
                                    (char *)app_utf8, 256, NULL, NULL);
        double v = n > 0 ? v3_get_volume(2, app_utf8, (size_t)n - 1) : -1;
        if (v >= 0) {
            slider_set(ID_M_APP_SLIDER, (int)(v * 100 + 0.5));
            pct_label(ID_M_APP_PCT, (int)(v * 100 + 0.5));
        }
        label_set(ID_M_APP_MUTE,
                  n > 0 && v3_get_muted(2, app_utf8, (size_t)n - 1) ? L"Unmute App" : L"Mute App");
    }
    {
        IMMDevice *dev = default_device(0);
        if (dev) {
            IPropertyStore *props = NULL;
            if (SUCCEEDED(IMMDevice_OpenPropertyStore(dev, STGM_READ, &props)) && props) {
                static const PROPERTYKEY friendly = {
                    {0xa45c254e, 0xdf1c, 0x4efd,
                     {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
                PROPVARIANT pv;
                PropVariantInit(&pv);
                if (SUCCEEDED(IPropertyStore_GetValue(props, &friendly, &pv)) &&
                    pv.vt == VT_LPWSTR && pv.pwszVal) {
                    wchar_t buf[300];
                    _snwprintf(buf, 300, L"Output: %s", pv.pwszVal);
                    label_set(ID_M_DEVICE_LBL, buf);
                }
                PropVariantClear(&pv);
                IPropertyStore_Release(props);
            }
            IMMDevice_Release(dev);
        }
    }
    label_set(ID_HDR_STATUS, g_panic ? L"PAUSED | PANIC STOP" : L"ONLINE | HOOK ACTIVE");
    label_set(ID_A_PANIC, g_panic ? L"Resume Mouse Hooks" : L"Emergency Stop Hooks");
    PROCESS_MEMORY_COUNTERS pmc;
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        wchar_t buf[160];
        _snwprintf(buf, 160,
            L"Process RAM: %.1f MB  |  24 Built-in OSD Themes  |  Blood + Win32, Zero WebView2",
            pmc.WorkingSetSize / 1048576.0);
        label_set(ID_A_RAM, buf);
    }
}

static void refresh_controls(void) {
    g_refreshing = 1;
    ZoneC *z = sel_zone();
    check_set(ID_Q_ENABLE, z->enabled);
    check_set(ID_Q_HIGHLIGHT, z->show_highlight);
    check_set(ID_Q_AUTOSTART, g_cfg.start_at_login);
    check_set(ID_Q_OSD, g_cfg.osd_enabled);
    /* Scroll Areas */
    HWND zcombo = ctrl_by_id(ID_Z_COMBO);
    if (zcombo) {
        SendMessageW(zcombo, CB_RESETCONTENT, 0, 0);
        for (int i = 0; i < g_cfg.zone_count; i++)
            SendMessageW(zcombo, CB_ADDSTRING, 0, (LPARAM)g_cfg.zones[i].name);
        SendMessageW(zcombo, CB_SETCURSEL, g_sel_zone, 0);
    }
    label_set(ID_Z_NAME, z->name);
    check_set(ID_Z_ACTIVE, z->enabled);
    check_set(ID_Z_HIGHLIGHT, z->show_highlight);
    for (int i = 0; i < 4; i++) check_set(ID_Z_EDGE0 + i, z->edge == i);
    slider_set(ID_Z_H_SLIDER, z->h);
    edit_set_int(ID_Z_H_EDIT, z->h);
    slider_set(ID_Z_W_SLIDER, z->w);
    edit_set_int(ID_Z_W_EDIT, z->w);
    combo_set(ID_Z_TARGET, z->target_kind);
    label_set(ID_Z_APP, z->target_app);
    slider_set(ID_Z_STEP_SLIDER, z->step);
    pct_label(ID_Z_STEP_LBL, z->step);
    check_set(ID_Z_MIDMUTE, z->middle_mute);
    check_set(ID_Z_INVERT, z->invert);
    /* Volume Popup */
    check_set(ID_O_ENABLE, g_cfg.osd_enabled);
    combo_set(ID_O_THEME, g_cfg.osd_theme);
    combo_set(ID_O_POSITION, g_cfg.osd_position);
    slider_set(ID_O_DUR_SLIDER, g_cfg.osd_duration);
    wchar_t dur[32];
    _snwprintf(dur, 32, L"%.1f sec", g_cfg.osd_duration / 1000.0);
    label_set(ID_O_DUR_LBL, dur);
    check_set(ID_O_HIDE_FS, g_cfg.osd_hide_fs);
    check_set(ID_O_SHOW_TARGET, g_cfg.osd_show_target);
    check_set(ID_O_SHOW_PCT, g_cfg.osd_show_pct);
    /* Gallery */
    slider_set(ID_O_RADIUS_SLIDER, g_cfg.osd_radius);
    wchar_t rad[32];
    _snwprintf(rad, 32, L"%dpx", g_cfg.osd_radius);
    label_set(ID_O_RADIUS_LBL, rad);
    slider_set(ID_O_PREVIEW_SLIDER, g_gallery_pct);
    pct_label(ID_O_PREVIEW_PCT, g_gallery_pct);
    slider_set(ID_G_SLIDER, g_gallery_pct);
    pct_label(ID_G_PCT, g_gallery_pct);
    label_set(ID_G_MUTE, g_gallery_muted ? L"Unmute" : L"Mute");
    HWND glist = ctrl_by_id(ID_G_LIST);
    if (glist) SendMessageW(glist, LB_SETCURSEL, g_cfg.osd_theme, 0);
    /* Advanced */
    slider_set(ID_A_MIN_SLIDER, (int)(z->min_volume * 100 + 0.5));
    pct_label(ID_A_MIN_PCT, (int)(z->min_volume * 100 + 0.5));
    slider_set(ID_A_MAX_SLIDER, (int)(z->max_volume * 100 + 0.5));
    pct_label(ID_A_MAX_PCT, (int)(z->max_volume * 100 + 0.5));
    int soft_idx = z->soft_start <= 0.001 ? 0 : z->soft_start <= 0.06 ? 1 :
                   z->soft_start <= 0.09 ? 2 : z->soft_start <= 0.12 ? 3 : 4;
    combo_set(ID_A_SOFT_COMBO, soft_idx);
    check_set(ID_A_ACCEL, z->acceleration);
    check_set(ID_A_NIGHT, g_cfg.night_enabled);
    edit_set_int(ID_A_NIGHT_START, g_cfg.night_start);
    edit_set_int(ID_A_NIGHT_END, g_cfg.night_end);
    slider_set(ID_A_NIGHT_CAP_SLIDER, (int)(g_cfg.night_max * 100 + 0.5));
    pct_label(ID_A_NIGHT_CAP_PCT, (int)(g_cfg.night_max * 100 + 0.5));
    check_set(ID_A_FS_PAUSE, g_cfg.disable_fullscreen);
    check_set(ID_A_FS_VIDEO, g_cfg.allow_fullscreen_video);
    refresh_mixer();
    g_refreshing = 0;
    if (g_settings_wnd) InvalidateRect(g_settings_wnd, NULL, TRUE);
    invalidate_previews();
}

static void show_tab(int tab) {
    g_tab = tab;
    for (int i = 0; i < g_ctrl_count; i++) {
        int visible = g_ctrls[i].tab < 0 || g_ctrls[i].tab == tab;
        ShowWindow(g_ctrls[i].hwnd, visible ? SW_SHOW : SW_HIDE);
    }
    if (tab == 4) { refresh_apps(); }
    refresh_controls();
}

static void build_settings_controls(void) {
    static const wchar_t *nav[6] = {
        L"Quick Setup", L"Scroll Areas", L"Volume Popup",
        L"OSD Gallery", L"Audio Mixer", L"Advanced"
    };
    for (int i = 0; i < 6; i++)
        add_btn(-1, nav[i], 14, 92 + i * 46, 168, 38, ID_NAV0 + i);
    HWND title_lbl = add_label(-1, L"VOLUME 3", 16, 12, 168, 0);
    if (title_lbl) SendMessageW(title_lbl, WM_SETFONT, (WPARAM)g_font_title, TRUE);
    add_label(-1, L"Blood + Win32 HUD", 16, 44, 168, 0);
    add_label(-1, L"Master Sound", 214, 16, 100, 0);
    add_slider(-1, 318, 10, 280, ID_HDR_SLIDER, 0, 100);
    add_label(-1, L"50%", 604, 16, 48, ID_HDR_PCT);
    add_btn(-1, L"Mute", 652, 10, 74, 30, ID_HDR_MUTE);
    add_btn(-1, L"Show Popup", 732, 10, 112, 30, ID_HDR_POPUP);
    add_label(-1, L"ONLINE | HOOK ACTIVE", 214, 44, 260, ID_HDR_STATUS);
    add_btn(-1, L"Save & Close", 732, 596, 112, 32, ID_SAVE_CLOSE);

    /* Quick Setup */
    add_label(0, L"1. Choose Screen Edge For Scroll Volume", 214, 82, 500, 0);
    add_btn(0, L"Windows Taskbar (Bottom)", 214, 112, 300, 44, ID_Q_EDGE0);
    add_btn(0, L"Top Screen Edge", 528, 112, 300, 44, ID_Q_EDGE0 + 1);
    add_btn(0, L"Left Screen Edge", 214, 164, 300, 44, ID_Q_EDGE0 + 2);
    add_btn(0, L"Right Screen Edge", 528, 164, 300, 44, ID_Q_EDGE0 + 3);
    add_label(0, L"2. Everyday Controls", 214, 228, 400, 0);
    add_check(0, L"Enable Scroll Volume Control", 214, 258, 460, ID_Q_ENABLE);
    add_check(0, L"Show Highlight Area on Screen (Click-Through)", 214, 292, 520, ID_Q_HIGHLIGHT);
    add_check(0, L"Start Automatically With Windows", 214, 326, 460, ID_Q_AUTOSTART);
    add_check(0, L"Show Volume Popup (OSD) When Scrolling", 214, 360, 460, ID_Q_OSD);
    add_label(0, L"Quick Tips & Shortcuts", 214, 412, 400, 0);
    add_ctrl(0, L"STATIC",
        L"Move your mouse over the taskbar/screen edge and spin the wheel.\n"
        L"Fullscreen YouTube / video players still change volume.\n"
        L"Hotkeys: Ctrl+Alt+V highlight  |  Ctrl+Alt+Shift+Esc emergency stop.",
        SS_LEFT, 214, 440, 620, 54, 0);
    add_label(0, L"Volume Presets:", 214, 502, 130, 0);
    static const wchar_t *presets[5] = {L"0%", L"25%", L"50%", L"75%", L"100%"};
    for (int i = 0; i < 5; i++)
        add_btn(0, presets[i], 350 + i * 86, 496, 76, 30, ID_PRESET0 + i);
    add_label(0, L"Test: hover here and scroll mouse wheel", 214, 540, 560, ID_Q_TEST_LBL);

    /* Scroll Areas */
    add_label(1, L"Area Selection & Screen Position", 214, 82, 420, 0);
    add_combo(1, 214, 110, 330, ID_Z_COMBO);
    add_btn(1, L"+ New Area", 556, 109, 122, 28, ID_Z_ADD);
    add_btn(1, L"Delete Area", 686, 109, 122, 28, ID_Z_DEL);
    add_label(1, L"Name:", 214, 150, 48, 0);
    add_edit(1, 266, 147, 200, ID_Z_NAME, 0);
    add_check(1, L"Active", 480, 148, 90, ID_Z_ACTIVE);
    add_check(1, L"Show Highlight", 580, 148, 170, ID_Z_HIGHLIGHT);
    add_label(1, L"Screen Edge:", 214, 188, 96, 0);
    add_ctrl(1, L"BUTTON", L"Taskbar (Bottom)", BS_AUTORADIOBUTTON, 316, 186, 140, 24, ID_Z_EDGE0);
    add_ctrl(1, L"BUTTON", L"Top", BS_AUTORADIOBUTTON, 462, 186, 70, 24, ID_Z_EDGE0 + 1);
    add_ctrl(1, L"BUTTON", L"Left", BS_AUTORADIOBUTTON, 538, 186, 70, 24, ID_Z_EDGE0 + 2);
    add_ctrl(1, L"BUTTON", L"Right", BS_AUTORADIOBUTTON, 614, 186, 80, 24, ID_Z_EDGE0 + 3);
    add_label(1, L"Exact Height & Width (px)", 214, 230, 400, 0);
    add_label(1, L"Height:", 214, 262, 60, 0);
    add_slider(1, 280, 256, 360, ID_Z_H_SLIDER, 16, 1080);
    add_edit(1, 648, 258, 62, ID_Z_H_EDIT, 1);
    add_btn(1, L"Apply", 716, 257, 76, 26, ID_Z_H_APPLY);
    add_btn(1, L"Taskbar Auto", 280, 290, 110, 24, ID_Z_H_CHIP0);
    add_btn(1, L"Slim (36px)", 396, 290, 100, 24, ID_Z_H_CHIP0 + 1);
    add_btn(1, L"Half (50%)", 502, 290, 100, 24, ID_Z_H_CHIP0 + 2);
    add_btn(1, L"Full Height", 608, 290, 110, 24, ID_Z_H_CHIP0 + 3);
    add_label(1, L"Width:", 214, 330, 60, 0);
    add_slider(1, 280, 324, 360, ID_Z_W_SLIDER, 16, 2560);
    add_edit(1, 648, 326, 62, ID_Z_W_EDIT, 1);
    add_btn(1, L"Apply", 716, 325, 76, 26, ID_Z_W_APPLY);
    add_btn(1, L"Slim (36px)", 280, 358, 100, 24, ID_Z_W_CHIP0);
    add_btn(1, L"Medium (80px)", 386, 358, 114, 24, ID_Z_W_CHIP0 + 1);
    add_btn(1, L"Half (50%)", 506, 358, 100, 24, ID_Z_W_CHIP0 + 2);
    add_btn(1, L"Full Width", 612, 358, 110, 24, ID_Z_W_CHIP0 + 3);
    add_label(1, L"Audio Target & Wheel Action", 214, 402, 420, 0);
    add_label(1, L"Sound Target:", 214, 434, 104, 0);
    add_combo(1, 324, 431, 300, ID_Z_TARGET);
    combo_fill(ID_Z_TARGET, TARGET_NAMES, 4);
    add_label(1, L"App Name:", 214, 470, 104, 0);
    add_edit(1, 324, 467, 300, ID_Z_APP, 0);
    add_label(1, L"Scroll Step:", 214, 506, 104, 0);
    add_slider(1, 324, 500, 300, ID_Z_STEP_SLIDER, 1, 25);
    add_label(1, L"2%", 632, 506, 50, ID_Z_STEP_LBL);
    add_check(1, L"Middle-Click Wheel to Mute / Unmute", 214, 540, 320, ID_Z_MIDMUTE);
    add_check(1, L"Invert Scroll Direction", 544, 540, 240, ID_Z_INVERT);

    /* Volume Popup */
    add_label(2, L"Popup Theme, Position & Neon Accent", 214, 82, 500, 0);
    add_check(2, L"Enable On-Screen Volume Popup (OSD)", 214, 112, 380, ID_O_ENABLE);
    add_btn(2, L"Show Popup Now", 640, 108, 168, 30, ID_O_TEST);
    add_label(2, L"Popup Theme:", 214, 158, 120, 0);
    add_combo(2, 340, 155, 320, ID_O_THEME);
    combo_fill(ID_O_THEME, THEME_NAMES, 24);
    add_label(2, L"Screen Position:", 214, 198, 120, 0);
    add_combo(2, 340, 195, 320, ID_O_POSITION);
    combo_fill(ID_O_POSITION, POSITION_NAMES, 8);
    add_label(2, L"Accent Color:", 214, 240, 120, 0);
    static const wchar_t *accents[6] = {L"Cyan", L"Indigo", L"Emerald", L"Rose", L"Amber", L"Violet"};
    for (int i = 0; i < 6; i++)
        add_btn(2, accents[i], 340 + (i % 3) * 140, 236 + (i / 3) * 38, 128, 30, ID_O_ACCENT0 + i);
    add_label(2, L"Timing & Display Details", 214, 336, 420, 0);
    add_label(2, L"Stay Visible:", 214, 368, 120, 0);
    add_slider(2, 340, 362, 320, ID_O_DUR_SLIDER, 300, 6000);
    add_label(2, L"1.2 sec", 668, 368, 90, ID_O_DUR_LBL);
    add_check(2, L"Hide Popup During Fullscreen Apps / Games", 214, 406, 460, ID_O_HIDE_FS);
    add_check(2, L"Show Target Name in Popup", 214, 440, 420, ID_O_SHOW_TARGET);
    add_check(2, L"Show Percentage Readout (%) in Popup", 214, 474, 420, ID_O_SHOW_PCT);
    add_label(2, L"Corner Radius:", 470, 406, 120, 0);
    add_slider(2, 596, 400, 160, ID_O_RADIUS_SLIDER, 0, 40);
    add_label(2, L"18px", 762, 406, 54, ID_O_RADIUS_LBL);
    add_btn(2, L"Custom Accent...", 596, 436, 180, 30, ID_O_CUSTOM_ACCENT);
    add_label(2, L"OSD Preview", 214, 530, 140, 0);
    g_preview_wnds[0] = add_ctrl(2, L"Volume3Preview", L"", 0, 380, 522, 440, 104, 0);
    add_slider(2, 214, 556, 130, ID_O_PREVIEW_SLIDER, 0, 100);
    add_label(2, L"68%", 214, 588, 60, ID_O_PREVIEW_PCT);

    /* OSD Gallery */
    add_label(3, L"Preview:", 214, 86, 64, 0);
    add_slider(3, 282, 80, 220, ID_G_SLIDER, 0, 100);
    add_label(3, L"68%", 508, 86, 44, ID_G_PCT);
    add_btn(3, L"Mute", 556, 80, 74, 28, ID_G_MUTE);
    add_btn(3, L"Pop Live", 638, 80, 96, 28, ID_G_POP);
    add_label(3, L"All 24 Themes — click to select, preview below", 214, 122, 520, 0);
    HWND glist = add_ctrl(3, L"LISTBOX", L"",
        LBS_NOTIFY | WS_VSCROLL | WS_BORDER, 214, 148, 360, 300, ID_G_LIST);
    if (glist) {
        for (int i = 0; i < 24; i++)
            SendMessageW(glist, LB_ADDSTRING, 0, (LPARAM)THEME_NAMES[i]);
    }
    add_label(3, L"Live preview:", 592, 148, 220, 0);
    g_preview_wnds[1] = add_ctrl(3, L"Volume3Preview", L"", 0, 584, 172, 236, 298, 0);

    /* Audio Mixer */
    add_label(4, L"System Endpoints", 214, 82, 300, 0);
    add_btn(4, L"Refresh Running Apps", 620, 78, 188, 28, ID_M_REFRESH);
    add_label(4, L"Main Speakers:", 214, 124, 118, 0);
    add_btn(4, L"Mute", 336, 118, 82, 28, ID_M_MASTER_MUTE);
    add_slider(4, 426, 118, 300, ID_M_MASTER_SLIDER, 0, 100);
    add_label(4, L"50%", 732, 124, 54, ID_M_MASTER_PCT);
    add_label(4, L"Microphone:", 214, 170, 118, 0);
    add_btn(4, L"Mute", 336, 164, 82, 28, ID_M_MIC_MUTE);
    add_slider(4, 426, 164, 300, ID_M_MIC_SLIDER, 0, 100);
    add_label(4, L"100%", 732, 170, 54, ID_M_MIC_PCT);
    add_label(4, L"Output: --", 214, 200, 620, ID_M_DEVICE_LBL);
    add_label(4, L"Per-App Session Mixer", 214, 228, 360, 0);
    add_label(4, L"Running App:", 214, 262, 110, 0);
    add_combo(4, 330, 259, 280, ID_M_APP_COMBO);
    add_btn(4, L"Assign App to Scroll Area", 618, 258, 190, 28, ID_M_APP_ASSIGN);
    add_btn(4, L"Mute App", 214, 306, 110, 28, ID_M_APP_MUTE);
    add_slider(4, 330, 306, 396, ID_M_APP_SLIDER, 0, 100);
    add_label(4, L"100%", 732, 312, 54, ID_M_APP_PCT);

    /* Advanced */
    add_label(5, L"Volume Safety Limits & Fast Scroll", 214, 82, 460, 0);
    add_label(5, L"Min Vol:", 214, 114, 70, 0);
    add_slider(5, 290, 108, 180, ID_A_MIN_SLIDER, 0, 100);
    add_label(5, L"0%", 476, 114, 44, ID_A_MIN_PCT);
    add_label(5, L"Max Vol:", 526, 114, 70, 0);
    add_slider(5, 602, 108, 150, ID_A_MAX_SLIDER, 0, 100);
    add_label(5, L"100%", 758, 114, 50, ID_A_MAX_PCT);
    add_label(5, L"Jump Cap:", 214, 152, 76, 0);
    add_combo(5, 296, 149, 170, ID_A_SOFT_COMBO);
    static const wchar_t *softs[5] = {
        L"No Limit", L"Max 5% Jump", L"Max 8% Jump", L"Max 10% Jump", L"Max 15% Jump"
    };
    combo_fill(ID_A_SOFT_COMBO, softs, 5);
    add_check(5, L"Fast Scroll Boost (Acceleration)", 486, 150, 320, ID_A_ACCEL);
    add_label(5, L"Night Quiet Mode", 214, 202, 300, 0);
    add_check(5, L"Enable Night Volume Cap", 214, 232, 240, ID_A_NIGHT);
    add_label(5, L"Start Hr:", 462, 234, 64, 0);
    add_edit(5, 530, 231, 48, ID_A_NIGHT_START, 1);
    add_label(5, L"End Hr:", 590, 234, 58, 0);
    add_edit(5, 652, 231, 48, ID_A_NIGHT_END, 1);
    add_btn(5, L"Apply", 708, 230, 84, 26, ID_A_NIGHT_APPLY);
    add_label(5, L"Night Cap Limit:", 214, 276, 130, 0);
    add_slider(5, 350, 270, 330, ID_A_NIGHT_CAP_SLIDER, 0, 100);
    add_label(5, L"30%", 686, 276, 54, ID_A_NIGHT_CAP_PCT);
    add_label(5, L"Fullscreen Guard, System & Telemetry", 214, 326, 500, 0);
    add_check(5, L"Pause Scroll Areas During Fullscreen Games", 214, 356, 480, ID_A_FS_PAUSE);
    add_check(5, L"Allow Volume in Fullscreen Video / YouTube", 214, 388, 480, ID_A_FS_VIDEO);
    add_btn(5, L"Open Config Folder", 214, 428, 186, 32, ID_A_OPEN_FOLDER);
    add_btn(5, L"Emergency Stop Hooks", 412, 428, 210, 32, ID_A_PANIC);
    add_btn(5, L"Reset Defaults", 634, 428, 174, 32, ID_A_RESET);
    add_label(5, L"Process RAM: --", 214, 478, 620, ID_A_RAM);
    add_btn(5, L"Export Config...", 214, 512, 186, 32, ID_A_EXPORT);
    add_btn(5, L"Import Config...", 412, 512, 186, 32, ID_A_IMPORT);
}

static void test_osd_popup(void) {
    double v = v3_get_volume(0, NULL, 0);
    if (v < 0) v = g_gallery_pct / 100.0;
    int64_t scr[5] = {0, 0, 1920, 1080, 1000};
    v3_screen(scr, 5);
    int w = 320, h = 96;
    if (g_cfg.osd_theme == 2) { w = 84; h = 240; }
    else if (g_cfg.osd_theme == 9 || g_cfg.osd_theme == 16) { w = 148; h = 148; }
    else if (g_cfg.osd_theme == 12) { w = 280; h = 56; }
    int x = (int)scr[0] + ((int)scr[2] - w) / 2;
    int y = (int)scr[1] + 28;
    if (g_cfg.osd_position == 1) x = (int)scr[0] + 28;
    else if (g_cfg.osd_position == 2) x = (int)(scr[0] + scr[2]) - w - 28;
    else if (g_cfg.osd_position >= 3 && g_cfg.osd_position <= 5) {
        y = (int)(scr[1] + scr[3]) - h - 64;
        if (g_cfg.osd_position == 4) x = (int)scr[0] + 28;
        if (g_cfg.osd_position == 5) x = (int)(scr[0] + scr[2]) - w - 28;
    } else if (g_cfg.osd_position == 6) {
        y = (int)scr[1] + ((int)scr[3] - h) / 2;
    }
    const char *label = "Master Volume";
    v3_show_osd(x, y, w, h, (int)(v * 100 + 0.5),
                v3_get_muted(0, NULL, 0), g_cfg.osd_theme,
                (int64_t)g_cfg.osd_accent, g_cfg.osd_duration,
                (const uint8_t *)label, strlen(label));
}

static void on_slider(int id) {
    if (g_refreshing) return;
    ZoneC *z = sel_zone();
    int v = slider_get(id);
    switch (id) {
    case ID_HDR_SLIDER:
    case ID_M_MASTER_SLIDER:
        v3_set_volume(0, NULL, 0, v / 100.0);
        refresh_mixer();
        break;
    case ID_M_MIC_SLIDER:
        v3_set_volume(1, NULL, 0, v / 100.0);
        refresh_mixer();
        break;
    case ID_M_APP_SLIDER: {
        int idx = combo_get(ID_M_APP_COMBO);
        if (idx < g_app_count) {
            uint8_t app[256];
            int n = WideCharToMultiByte(CP_UTF8, 0, g_app_names[idx], -1,
                                        (char *)app, 256, NULL, NULL);
            if (n > 0) v3_set_volume(2, app, (size_t)n - 1, v / 100.0);
        }
        refresh_mixer();
        break;
    }
    case ID_Z_H_SLIDER:
        z->h = v; zone_realign(z); edit_set_int(ID_Z_H_EDIT, v); cfg_apply();
        break;
    case ID_Z_W_SLIDER:
        z->w = v; zone_realign(z); edit_set_int(ID_Z_W_EDIT, v); cfg_apply();
        break;
    case ID_Z_STEP_SLIDER:
        z->step = v; pct_label(ID_Z_STEP_LBL, v); cfg_apply();
        break;
    case ID_O_DUR_SLIDER: {
        g_cfg.osd_duration = v;
        wchar_t dur[32];
        _snwprintf(dur, 32, L"%.1f sec", v / 1000.0);
        label_set(ID_O_DUR_LBL, dur);
        cfg_apply();
        break;
    }
    case ID_G_SLIDER:
    case ID_O_PREVIEW_SLIDER:
        g_gallery_pct = v; pct_label(ID_G_PCT, v); pct_label(ID_O_PREVIEW_PCT, v);
        slider_set(ID_G_SLIDER, v);
        slider_set(ID_O_PREVIEW_SLIDER, v);
        invalidate_previews();
        break;
    case ID_O_RADIUS_SLIDER: {
        g_cfg.osd_radius = v;
        wchar_t rad[32];
        _snwprintf(rad, 32, L"%dpx", v);
        label_set(ID_O_RADIUS_LBL, rad);
        cfg_apply();
        invalidate_previews();
        break;
    }
    case ID_A_MIN_SLIDER:
        z->min_volume = v / 100.0; pct_label(ID_A_MIN_PCT, v); cfg_apply();
        break;
    case ID_A_MAX_SLIDER:
        z->max_volume = v / 100.0; pct_label(ID_A_MAX_PCT, v); cfg_apply();
        break;
    case ID_A_NIGHT_CAP_SLIDER:
        g_cfg.night_max = v / 100.0; pct_label(ID_A_NIGHT_CAP_PCT, v); cfg_apply();
        break;
    }
}

static void on_command(int id, int notify) {
    if (g_refreshing) return;
    ZoneC *z = sel_zone();
    if (id >= ID_NAV0 && id < ID_NAV0 + 6) { show_tab(id - ID_NAV0); return; }
    if (id >= ID_Q_EDGE0 && id < ID_Q_EDGE0 + 4) {
        z->edge = id - ID_Q_EDGE0;
        zone_realign(z);
        cfg_apply();
        refresh_controls();
        return;
    }
    if (id >= ID_Z_EDGE0 && id < ID_Z_EDGE0 + 4) {
        z->edge = id - ID_Z_EDGE0;
        zone_realign(z);
        cfg_apply();
        refresh_controls();
        return;
    }
    if (id >= ID_Z_H_CHIP0 && id < ID_Z_H_CHIP0 + 4) {
        int64_t scr[5] = {0, 0, 1920, 1080, 1000};
        v3_screen(scr, 5);
        int vals[4] = {48, 36, (int)scr[3] / 2, (int)scr[3]};
        z->h = vals[id - ID_Z_H_CHIP0];
        zone_realign(z);
        cfg_apply();
        refresh_controls();
        return;
    }
    if (id >= ID_Z_W_CHIP0 && id < ID_Z_W_CHIP0 + 4) {
        int64_t scr[5] = {0, 0, 1920, 1080, 1000};
        v3_screen(scr, 5);
        int vals[4] = {36, 80, (int)scr[2] / 2, (int)scr[2]};
        z->w = vals[id - ID_Z_W_CHIP0];
        zone_realign(z);
        cfg_apply();
        refresh_controls();
        return;
    }
    if (id >= ID_O_ACCENT0 && id < ID_O_ACCENT0 + 6) {
        static const unsigned accents[6] = {
            0x38BDF8, 0x818CF8, 0x10B981, 0xF43F5E, 0xF59E0B, 0x8B5CF6
        };
        g_cfg.osd_accent = accents[id - ID_O_ACCENT0];
        cfg_apply();
        test_osd_popup();
        return;
    }
    if (id >= ID_PRESET0 && id < ID_PRESET0 + 5) {
        static const int presets[5] = {0, 25, 50, 75, 100};
        v3_set_volume(0, NULL, 0, presets[id - ID_PRESET0] / 100.0);
        v3_set_muted(0, NULL, 0, 0);
        refresh_mixer();
        test_osd_popup();
        return;
    }
    switch (id) {
    case ID_O_CUSTOM_ACCENT: {
        static COLORREF custom_colors[16] = {0};
        CHOOSECOLORW cc = {0};
        cc.lStructSize = sizeof(cc);
        cc.hwndOwner = g_settings_wnd;
        cc.rgbResult = RGB((g_cfg.osd_accent >> 16) & 255,
                           (g_cfg.osd_accent >> 8) & 255, g_cfg.osd_accent & 255);
        cc.lpCustColors = custom_colors;
        cc.Flags = CC_FULLOPEN | CC_RGBINIT;
        if (ChooseColorW(&cc)) {
            g_cfg.osd_accent = ((unsigned)GetRValue(cc.rgbResult) << 16) |
                               ((unsigned)GetGValue(cc.rgbResult) << 8) |
                               (unsigned)GetBValue(cc.rgbResult);
            cfg_apply();
            refresh_controls();
            test_osd_popup();
        }
        break;
    }
    case ID_A_EXPORT:
    case ID_A_IMPORT: {
        wchar_t file[MAX_PATH] = L"volume3.ini";
        OPENFILENAMEW ofn = {0};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = g_settings_wnd;
        ofn.lpstrFilter = L"Volume 3 config (*.ini)\0*.ini\0All files\0*.*\0";
        ofn.lpstrFile = file;
        ofn.nMaxFile = MAX_PATH;
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
        wchar_t cfg_path[MAX_PATH];
        cfg_path_w(cfg_path, MAX_PATH);
        if (id == ID_A_EXPORT) {
            if (GetSaveFileNameW(&ofn) && CopyFileW(cfg_path, file, FALSE))
                MessageBoxW(g_settings_wnd, L"Config exported.", L"Volume 3",
                            MB_ICONINFORMATION);
        } else {
            ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
            if (GetOpenFileNameW(&ofn) && CopyFileW(file, cfg_path, FALSE)) {
                cfg_load();
                cfg_apply();
                refresh_controls();
                MessageBoxW(g_settings_wnd, L"Config imported and applied.",
                            L"Volume 3", MB_ICONINFORMATION);
            }
        }
        break;
    }
    case ID_HDR_MUTE:
    case ID_M_MASTER_MUTE:
        v3_set_muted(0, NULL, 0, !v3_get_muted(0, NULL, 0));
        refresh_mixer();
        break;
    case ID_M_MIC_MUTE:
        v3_set_muted(1, NULL, 0, !v3_get_muted(1, NULL, 0));
        refresh_mixer();
        break;
    case ID_M_APP_MUTE: {
        int idx = combo_get(ID_M_APP_COMBO);
        if (idx < g_app_count) {
            uint8_t app[256];
            int n = WideCharToMultiByte(CP_UTF8, 0, g_app_names[idx], -1,
                                        (char *)app, 256, NULL, NULL);
            if (n > 0) v3_set_muted(2, app, (size_t)n - 1,
                                    !v3_get_muted(2, app, (size_t)n - 1));
        }
        refresh_mixer();
        break;
    }
    case ID_HDR_POPUP:
    case ID_O_TEST:
    case ID_G_POP:
        test_osd_popup();
        break;
    case ID_G_MUTE:
        g_gallery_muted = !g_gallery_muted;
        refresh_controls();
        break;
    case ID_Q_ENABLE:
    case ID_Z_ACTIVE:
        z->enabled = check_get(id);
        cfg_apply();
        refresh_controls();
        break;
    case ID_Q_HIGHLIGHT:
    case ID_Z_HIGHLIGHT:
        z->show_highlight = check_get(id);
        cfg_apply();
        refresh_controls();
        break;
    case ID_Q_AUTOSTART:
        g_cfg.start_at_login = check_get(id);
        cfg_apply();
        break;
    case ID_Q_OSD:
    case ID_O_ENABLE:
        g_cfg.osd_enabled = check_get(id);
        cfg_apply();
        refresh_controls();
        break;
    case ID_Z_COMBO:
        if (notify == CBN_SELCHANGE) {
            g_sel_zone = combo_get(id);
            refresh_controls();
        }
        break;
    case ID_Z_ADD:
        if (g_cfg.zone_count < MAX_ZONES) {
            ZoneC *nz = &g_cfg.zones[g_cfg.zone_count];
            *nz = *z;
            _snwprintf(nz->id, 64, L"zone-%d", g_cfg.zone_count + 1);
            _snwprintf(nz->name, 128, L"Scroll Area %d", g_cfg.zone_count + 1);
            g_sel_zone = g_cfg.zone_count;
            g_cfg.zone_count++;
            cfg_apply();
            refresh_controls();
        }
        break;
    case ID_Z_DEL:
        if (g_cfg.zone_count <= 1) {
            MessageBoxW(g_settings_wnd, L"At least one scroll area is required.",
                        L"Volume 3", MB_ICONINFORMATION);
        } else {
            for (int i = g_sel_zone; i < g_cfg.zone_count - 1; i++)
                g_cfg.zones[i] = g_cfg.zones[i + 1];
            g_cfg.zone_count--;
            if (g_sel_zone >= g_cfg.zone_count) g_sel_zone = g_cfg.zone_count - 1;
            cfg_apply();
            refresh_controls();
        }
        break;
    case ID_Z_NAME:
        if (notify == EN_KILLFOCUS) {
            GetWindowTextW(ctrl_by_id(id), z->name, 128);
            cfg_apply();
            refresh_controls();
        }
        break;
    case ID_Z_APP:
        if (notify == EN_KILLFOCUS) {
            GetWindowTextW(ctrl_by_id(id), z->target_app, 128);
            cfg_apply();
        }
        break;
    case ID_Z_H_APPLY:
        z->h = edit_get_int(ID_Z_H_EDIT, z->h);
        zone_realign(z);
        cfg_apply();
        refresh_controls();
        break;
    case ID_Z_W_APPLY:
        z->w = edit_get_int(ID_Z_W_EDIT, z->w);
        zone_realign(z);
        cfg_apply();
        refresh_controls();
        break;
    case ID_Z_TARGET:
        if (notify == CBN_SELCHANGE) {
            z->target_kind = combo_get(id);
            cfg_apply();
        }
        break;
    case ID_Z_MIDMUTE:
        z->middle_mute = check_get(id);
        cfg_apply();
        break;
    case ID_Z_INVERT:
        z->invert = check_get(id);
        cfg_apply();
        break;
    case ID_O_THEME:
        if (notify == CBN_SELCHANGE) {
            g_cfg.osd_theme = combo_get(id);
            cfg_apply();
            refresh_controls();
            test_osd_popup();
        }
        break;
    case ID_O_POSITION:
        if (notify == CBN_SELCHANGE) {
            g_cfg.osd_position = combo_get(id);
            cfg_apply();
            test_osd_popup();
        }
        break;
    case ID_O_HIDE_FS:
        g_cfg.osd_hide_fs = check_get(id);
        cfg_apply();
        break;
    case ID_O_SHOW_TARGET:
        g_cfg.osd_show_target = check_get(id);
        cfg_apply();
        break;
    case ID_O_SHOW_PCT:
        g_cfg.osd_show_pct = check_get(id);
        cfg_apply();
        break;
    case ID_G_LIST:
        if (notify == LBN_SELCHANGE || notify == LBN_DBLCLK) {
            HWND list = ctrl_by_id(id);
            int sel = list ? (int)SendMessageW(list, LB_GETCURSEL, 0, 0) : 0;
            if (sel >= 0 && sel < 24) {
                g_cfg.osd_theme = sel;
                cfg_apply();
                refresh_controls();
                if (notify == LBN_DBLCLK) test_osd_popup();
            }
        }
        break;
    case ID_M_REFRESH:
        refresh_apps();
        refresh_mixer();
        break;
    case ID_M_APP_COMBO:
        if (notify == CBN_SELCHANGE) refresh_mixer();
        break;
    case ID_M_APP_ASSIGN: {
        int idx = combo_get(ID_M_APP_COMBO);
        if (idx < g_app_count) {
            wcsncpy(z->target_app, g_app_names[idx], 127);
            z->target_kind = 2;
            cfg_apply();
            refresh_controls();
            MessageBoxW(g_settings_wnd, L"App assigned to the selected scroll area.",
                        L"Volume 3", MB_ICONINFORMATION);
        }
        break;
    }
    case ID_A_SOFT_COMBO:
        if (notify == CBN_SELCHANGE) {
            static const double softs[5] = {0.0, 0.05, 0.08, 0.10, 0.15};
            z->soft_start = softs[combo_get(id)];
            cfg_apply();
        }
        break;
    case ID_A_ACCEL:
        z->acceleration = check_get(id);
        cfg_apply();
        break;
    case ID_A_NIGHT:
        g_cfg.night_enabled = check_get(id);
        cfg_apply();
        break;
    case ID_A_NIGHT_APPLY:
        g_cfg.night_start = edit_get_int(ID_A_NIGHT_START, g_cfg.night_start) % 24;
        g_cfg.night_end = edit_get_int(ID_A_NIGHT_END, g_cfg.night_end) % 24;
        cfg_apply();
        refresh_controls();
        break;
    case ID_A_FS_PAUSE:
        g_cfg.disable_fullscreen = check_get(id);
        cfg_apply();
        break;
    case ID_A_FS_VIDEO:
        g_cfg.allow_fullscreen_video = check_get(id);
        cfg_apply();
        break;
    case ID_A_OPEN_FOLDER: {
        wchar_t path[MAX_PATH];
        cfg_path_w(path, MAX_PATH);
        wchar_t *slash = wcsrchr(path, L'\\');
        if (slash) *slash = 0;
        ShellExecuteW(g_settings_wnd, L"open", path, NULL, NULL, SW_SHOWNORMAL);
        break;
    }
    case ID_A_PANIC:
        queue_event(EV_TRAY_PANIC, 0, 0, 0);
        SetTimer(g_settings_wnd, 99, 300, NULL);
        break;
    case ID_A_RESET:
        if (MessageBoxW(g_settings_wnd, L"Reset all Volume 3 settings to default?",
                        L"Reset", MB_YESNO | MB_ICONQUESTION) == IDYES) {
            cfg_defaults();
            g_sel_zone = 0;
            cfg_apply();
            refresh_controls();
        }
        break;
    case ID_SAVE_CLOSE:
        cfg_apply();
        ShowWindow(g_settings_wnd, SW_HIDE);
        break;
    }
}

/* In-app OSD preview: draws the selected theme's shape (pill, tower,
 * orb, bar) with accent, radius, percentage and progress, shadcn zinc. */
static void draw_osd_preview(HDC dc, RECT area) {
    int theme = g_cfg.osd_theme;
    int pct = g_gallery_muted ? 0 : g_gallery_pct;
    unsigned rgb = g_gallery_muted ? 0xEF4444 : g_cfg.osd_accent;
    COLORREF accent = RGB((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
    int aw = area.right - area.left, ah = area.bottom - area.top;
    RECT card;
    if (theme == 2) { /* vertical tower */
        int w = 84, h = ah - 16;
        card.left = area.left + (aw - w) / 2;
        card.top = area.top + 8;
        card.right = card.left + w;
        card.bottom = card.top + h;
    } else if (theme == 9 || theme == 16) { /* orb / radar dial */
        int d = ah - 16;
        if (d > aw - 16) d = aw - 16;
        card.left = area.left + (aw - d) / 2;
        card.top = area.top + (ah - d) / 2;
        card.right = card.left + d;
        card.bottom = card.top + d;
    } else if (theme == 12 || theme == 5) { /* pill */
        int w = aw - 80, h = 52;
        if (w > 360) w = 360;
        card.left = area.left + (aw - w) / 2;
        card.top = area.top + (ah - h) / 2;
        card.right = card.left + w;
        card.bottom = card.top + h;
    } else {
        int w = aw - 48, h = 92;
        if (w > 420) w = 420;
        if (h > ah - 16) h = ah - 16;
        card.left = area.left + (aw - w) / 2;
        card.top = area.top + (ah - h) / 2;
        card.right = card.left + w;
        card.bottom = card.top + h;
    }
    int cw = card.right - card.left, ch = card.bottom - card.top;
    HBRUSH bg = CreateSolidBrush(theme == 21 ? RGB(250, 250, 250) : RGB(9, 9, 11));
    HPEN pen = CreatePen(PS_SOLID, 1, RGB(63, 63, 70));
    HGDIOBJ ob = SelectObject(dc, bg);
    HGDIOBJ op = SelectObject(dc, pen);
    if (theme == 9 || theme == 16) {
        draw_circle_osd(dc, area, g_gallery_pct, g_gallery_muted, accent,
                        theme == 16, L"Master", g_font_title, g_font);
        return;
    }
    if (theme == 18) {
        RECT arc_area = {area.left + 30, area.top + 6, area.right - 30, area.bottom - 6};
        draw_floating_arc(dc, arc_area, g_gallery_pct, g_gallery_muted, accent,
                          L"Master", g_font_title, g_font);
        return;
    }
    if (0)
        Ellipse(dc, card.left, card.top, card.right, card.bottom);
    else {
        int radius = (theme == 12 || theme == 5) ? ch : g_cfg.osd_radius * 2;
        RoundRect(dc, card.left, card.top, card.right, card.bottom, radius, radius);
    }
    SelectObject(dc, ob);
    SelectObject(dc, op);
    DeleteObject(bg);
    DeleteObject(pen);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, theme == 21 ? RGB(9, 9, 11) : RGB(250, 250, 250));
    SelectObject(dc, g_font_bold);
    wchar_t pct_text[32];
    if (g_gallery_muted) wcscpy(pct_text, L"MUTED");
    else _snwprintf(pct_text, 32, L"%d%%", g_gallery_pct);
    if (theme == 2) {
        RECT tr = {card.left, card.top + 8, card.right, card.top + 30};
        DrawTextW(dc, pct_text, -1, &tr, DT_CENTER | DT_SINGLELINE);
        RECT track = {card.left + cw / 2 - 9, card.top + 36, card.left + cw / 2 + 9, card.bottom - 14};
        HBRUSH tb = CreateSolidBrush(RGB(39, 39, 42));
        FillRect(dc, &track, tb);
        DeleteObject(tb);
        int fh = (track.bottom - track.top) * pct / 100;
        RECT fill = {track.left, track.bottom - fh, track.right, track.bottom};
        HBRUSH fb = CreateSolidBrush(accent);
        FillRect(dc, &fill, fb);
        DeleteObject(fb);
        return;
    }
    RECT name_rc = {card.left + 16, card.top + 10, card.right - 76, card.top + 34};
    DrawTextW(dc, THEME_NAMES[theme], -1, &name_rc,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    RECT pct_rc = {card.right - 72, card.top + 10, card.right - 14, card.top + 34};
    DrawTextW(dc, pct_text, -1, &pct_rc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    if (theme == 11 || theme == 15) {
        RECT eq_rc = {card.left + 16, card.bottom - 52, card.right - 16, card.bottom - 14};
        draw_equalizer(dc, eq_rc, pct, accent, theme == 15);
        return;
    }
    if (theme == 14) {
        RECT dot_rc = {card.left + 16, card.bottom - 46, card.right - 16, card.bottom - 14};
        draw_dot_matrix(dc, dot_rc, pct, accent);
        return;
    }
    RECT track = {card.left + 16, card.bottom - 26, card.right - 16, card.bottom - 16};
    HBRUSH tb = CreateSolidBrush(theme == 21 ? RGB(228, 228, 231) : RGB(39, 39, 42));
    HPEN tp = CreatePen(PS_SOLID, 1, theme == 21 ? RGB(228, 228, 231) : RGB(39, 39, 42));
    HGDIOBJ otb = SelectObject(dc, tb);
    HGDIOBJ otp = SelectObject(dc, tp);
    RoundRect(dc, track.left, track.top, track.right, track.bottom, 10, 10);
    SelectObject(dc, otb);
    SelectObject(dc, otp);
    DeleteObject(tb);
    DeleteObject(tp);
    int fw = (track.right - track.left) * pct / 100;
    if (fw > 8) {
        HBRUSH fb = CreateSolidBrush(accent);
        HPEN fp = CreatePen(PS_SOLID, 1, accent);
        HGDIOBJ ofb = SelectObject(dc, fb);
        HGDIOBJ ofp = SelectObject(dc, fp);
        RoundRect(dc, track.left, track.top, track.left + fw, track.bottom, 10, 10);
        SelectObject(dc, ofb);
        SelectObject(dc, ofp);
        DeleteObject(fb);
        DeleteObject(fp);
    }
}

static LRESULT CALLBACK preview_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        /* visible backdrop so the preview area is unmistakable */
        HBRUSH bg = CreateSolidBrush(RGB(9, 9, 11));
        HPEN pen = CreatePen(PS_SOLID, 1, RGB(63, 63, 70));
        HGDIOBJ ob = SelectObject(dc, bg);
        HGDIOBJ op = SelectObject(dc, pen);
        RoundRect(dc, 0, 0, rc.right, rc.bottom, 24, 24);
        SelectObject(dc, ob);
        SelectObject(dc, op);
        DeleteObject(bg);
        DeleteObject(pen);
        /* dotted grid like a design canvas */
        for (int y = 16; y < rc.bottom - 8; y += 20)
            for (int x = 16; x < rc.right - 8; x += 20)
                SetPixel(dc, x, y, RGB(63, 63, 70));
        RECT area = {8, 8, rc.right - 8, rc.bottom - 30};
        draw_osd_preview(dc, area);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(161, 161, 170));
        SelectObject(dc, g_font);
        RECT name_rc = {8, rc.bottom - 26, rc.right - 8, rc.bottom - 6};
        DrawTextW(dc, THEME_NAMES[g_cfg.osd_theme], -1, &name_rc,
                  DT_CENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        EndPaint(hwnd, &ps);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static LRESULT CALLBACK settings_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_COMMAND:
        on_command(LOWORD(wp), HIWORD(wp));
        return 0;
    case WM_MOUSEWHEEL: {
        if (g_tab == 0) {
            POINT pt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &pt);
            RECT test_rc = {206, 532, 844, 584};
            if (PtInRect(&test_rc, pt)) {
                int delta = GET_WHEEL_DELTA_WPARAM(wp);
                double cur = v3_get_volume(0, NULL, 0);
                if (cur < 0) cur = 0.5;
                ZoneC *z = sel_zone();
                double next = cur + (delta > 0 ? 1 : -1) * (z->step / 100.0);
                if (next < 0) next = 0;
                if (next > 1) next = 1;
                v3_set_volume(0, NULL, 0, next);
                v3_set_muted(0, NULL, 0, 0);
                wchar_t buf[128];
                _snwprintf(buf, 128,
                    L"Test scroll works! Volume: %d%% (scroll here again)",
                    (int)(next * 100 + 0.5));
                label_set(ID_Q_TEST_LBL, buf);
                refresh_mixer();
                test_osd_popup();
                return 0;
            }
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    case WM_HSCROLL:
        if (lp) on_slider(GetDlgCtrlID((HWND)lp));
        return 0;
    case WM_TIMER:
        if (wp == 99) {
            KillTimer(hwnd, 99);
            refresh_mixer();
        }
        return 0;
    case WM_ERASEBKGND: {
        HDC dc = (HDC)wp;
        RECT rc;
        GetClientRect(hwnd, &rc);
        HBRUSH bg = CreateSolidBrush(RGB(9, 9, 11)); /* zinc-950 */
        FillRect(dc, &rc, bg);
        DeleteObject(bg);
        RECT nav = {0, 0, 196, rc.bottom};
        HBRUSH nav_brush = CreateSolidBrush(RGB(12, 12, 14));
        FillRect(dc, &nav, nav_brush);
        DeleteObject(nav_brush);
        HBRUSH sep = CreateSolidBrush(RGB(39, 39, 42)); /* zinc-800 */
        RECT bar = {195, 0, 196, rc.bottom};
        FillRect(dc, &bar, sep);
        DeleteObject(sep);
        /* header card + per-tab section cards */
        static const RECT cards[6][4] = {
            {{206, 74, 844, 222}, {206, 222, 844, 404}, {206, 404, 844, 584}, {0, 0, 0, 0}},
            {{206, 74, 844, 222}, {206, 222, 844, 396}, {206, 396, 844, 580}, {0, 0, 0, 0}},
            {{206, 74, 844, 330}, {206, 330, 844, 516}, {206, 516, 844, 632}, {0, 0, 0, 0}},
            {{206, 74, 844, 470}, {0, 0, 0, 0}, {0, 0, 0, 0}, {0, 0, 0, 0}},
            {{206, 74, 844, 216}, {206, 216, 844, 360}, {0, 0, 0, 0}, {0, 0, 0, 0}},
            {{206, 74, 844, 196}, {206, 196, 844, 320}, {206, 320, 844, 530}, {0, 0, 0, 0}},
        };
        HBRUSH card_bg = CreateSolidBrush(RGB(24, 24, 27)); /* zinc-900 */
        HPEN card_pen = CreatePen(PS_SOLID, 1, RGB(39, 39, 42));
        HGDIOBJ ob = SelectObject(dc, card_bg);
        HGDIOBJ op = SelectObject(dc, card_pen);
        RoundRect(dc, 206, 6, 844, 68, 24, 24);
        for (int i = 0; i < 4; i++) {
            RECT c = cards[g_tab][i];
            if (c.right > c.left)
                RoundRect(dc, c.left, c.top, c.right, c.bottom, 24, 24);
        }
        SelectObject(dc, ob);
        SelectObject(dc, op);
        DeleteObject(card_bg);
        DeleteObject(card_pen);
        return 1;
    }
    case WM_DRAWITEM: {
        DRAWITEMSTRUCT *di = (DRAWITEMSTRUCT *)lp;
        if (di->CtlType != ODT_BUTTON) return FALSE;
        int id = (int)di->CtlID;
        wchar_t text[128] = L"";
        GetWindowTextW(di->hwndItem, text, 128);
        unsigned rgb = g_cfg.osd_accent;
        COLORREF accent = RGB((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
        int is_nav = id >= ID_NAV0 && id < ID_NAV0 + 6;
        int selected = is_nav && (id - ID_NAV0) == g_tab;
        int primary = id == ID_HDR_POPUP || id == ID_O_TEST || id == ID_G_POP ||
                      id == ID_Z_ADD || id == ID_M_APP_ASSIGN || id == ID_SAVE_CLOSE;
        int danger = id == ID_Z_DEL || id == ID_A_PANIC || id == ID_A_RESET;
        COLORREF fill = primary ? RGB(250, 250, 250) :
                        selected ? RGB(39, 39, 42) :
                        danger ? RGB(69, 10, 10) :
                        is_nav ? RGB(12, 12, 14) : RGB(39, 39, 42);
        if (di->itemState & ODS_SELECTED)
            fill = primary ? RGB(212, 212, 216) : RGB(63, 63, 70);
        HBRUSH brush = CreateSolidBrush(fill);
        HPEN pen = CreatePen(PS_SOLID, 1,
            primary ? RGB(250, 250, 250) : RGB(63, 63, 70));
        HGDIOBJ ob = SelectObject(di->hDC, brush);
        HGDIOBJ op = SelectObject(di->hDC, pen);
        RoundRect(di->hDC, di->rcItem.left, di->rcItem.top,
                  di->rcItem.right, di->rcItem.bottom, 16, 16);
        SelectObject(di->hDC, ob);
        SelectObject(di->hDC, op);
        DeleteObject(brush);
        DeleteObject(pen);
        SetBkMode(di->hDC, TRANSPARENT);
        SetTextColor(di->hDC, primary ? RGB(9, 9, 11) :
                     is_nav && !selected ? RGB(161, 161, 170) : RGB(250, 250, 250));
        SelectObject(di->hDC, is_nav || primary ? g_font_bold : g_font);
        if (selected) {
            HBRUSH dot = CreateSolidBrush(accent);
            HPEN dpen = CreatePen(PS_SOLID, 1, accent);
            HGDIOBJ dob = SelectObject(di->hDC, dot);
            HGDIOBJ dop = SelectObject(di->hDC, dpen);
            Ellipse(di->hDC, di->rcItem.left + 10,
                    (di->rcItem.top + di->rcItem.bottom) / 2 - 4,
                    di->rcItem.left + 18,
                    (di->rcItem.top + di->rcItem.bottom) / 2 + 4);
            SelectObject(di->hDC, dob);
            SelectObject(di->hDC, dop);
            DeleteObject(dot);
            DeleteObject(dpen);
        }
        RECT tr = di->rcItem;
        if (is_nav) tr.left += 26;
        DrawTextW(di->hDC, text, -1, &tr,
                  (is_nav ? DT_LEFT : DT_CENTER) | DT_VCENTER | DT_SINGLELINE);
        return TRUE;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        (void)dc;
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        HDC dc = (HDC)wp;
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(250, 250, 250));
        return (LRESULT)GetStockObject(NULL_BRUSH);
    }
    case WM_CTLCOLORBTN: {
        HDC dc = (HDC)wp;
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, RGB(226, 232, 240));
        static HBRUSH card = NULL;
        if (!card) card = CreateSolidBrush(RGB(24, 24, 27));
        return (LRESULT)card;
    }
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
        HDC dc = (HDC)wp;
        SetBkColor(dc, RGB(9, 9, 11));
        SetTextColor(dc, RGB(250, 250, 250));
        static HBRUSH edit_bg = NULL;
        if (!edit_bg) edit_bg = CreateSolidBrush(RGB(9, 9, 11));
        return (LRESULT)edit_bg;
    }
    case WM_CLOSE:
        cfg_apply();
        ShowWindow(hwnd, SW_HIDE);
        return 0;
    case WM_DESTROY:
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static void open_settings_window(void) {
    if (!g_cfg_loaded) cfg_load();
    else cfg_load();
    if (!g_settings_wnd) {
        INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_BAR_CLASSES};
        InitCommonControlsEx(&icc);
        g_font = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        g_font_bold = CreateFontW(-16, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        g_font_title = CreateFontW(-22, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
        WNDCLASSW wc = {0};
        wc.lpfnWndProc = settings_proc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512));
        wc.lpszClassName = L"Volume3BloodSettings";
        RegisterClassW(&wc);
        int64_t scr[5] = {0, 0, 1920, 1080, 1000};
        v3_screen(scr, 5);
        int w = 864, h = 664;
        int x = (int)scr[0] + ((int)scr[2] - w) / 2;
        int y = (int)scr[1] + ((int)scr[3] - h) / 2;
        g_settings_wnd = CreateWindowExW(0, L"Volume3BloodSettings",
            L"Volume 3 Settings", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
            x, y, w, h, NULL, NULL, GetModuleHandleW(NULL), NULL);
        if (!g_settings_wnd) return;
        WNDCLASSW pwc = {0};
        pwc.lpfnWndProc = preview_proc;
        pwc.hInstance = GetModuleHandleW(NULL);
        pwc.lpszClassName = L"Volume3Preview";
        RegisterClassW(&pwc);
        build_settings_controls();
    }
    cfg_apply();
    show_tab(g_tab);
    ShowWindow(g_settings_wnd, SW_SHOW);
    SetForegroundWindow(g_settings_wnd);
}

#endif /* _WIN32 */
