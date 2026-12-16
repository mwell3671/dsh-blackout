// dsh-blackout - tiny native Win32 screen blackout overlay (no CRT, no .NET).
// Builds to a ~10 KB executable; private working set is typically well under 1 MB.
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <intrin.h>

#pragma comment(linker, "/ENTRY:EntryPoint")
#pragma comment(linker, "/NODEFAULTLIB")

static HHOOK g_hookKb = 0;
static HHOOK g_hookMs = 0;
static HWND g_hwnd = 0;
static ULONGLONG g_lastInput = 0;
static ULONGLONG g_idleMs = 600000ULL;
static BOOL g_shown = FALSE;
static WCHAR g_logPath[MAX_PATH];

BOOL WINAPI K32EmptyWorkingSet(HANDLE hProcess);

typedef struct { char buf[256]; int len; } LINE;

static void Put(LINE* l, const char* s) { while (*s && l->len < 240) l->buf[l->len++] = *s++; }
static void PutInt(LINE* l, long long v) {
    char tmp[24]; int n = 0;
    unsigned long long u;
    if (v < 0) { l->buf[l->len++] = '-'; u = (unsigned long long)(-v); } else u = (unsigned long long)v;
    do { tmp[n++] = (char)('0' + (u % 10)); u /= 10; } while (u);
    while (n > 0) l->buf[l->len++] = tmp[--n];
}
static void LineBegin(LINE* l) {
    SYSTEMTIME st; GetLocalTime(&st);
    l->len = 0;
    PutInt(l, st.wHour); Put(l, ":");
    if (st.wMinute < 10) Put(l, "0"); PutInt(l, st.wMinute); Put(l, ":");
    if (st.wSecond < 10) Put(l, "0"); PutInt(l, st.wSecond); Put(l, " ");
}
static void LineEnd(LINE* l) {
    l->buf[l->len++] = '\r'; l->buf[l->len++] = '\n';
    HANDLE h = CreateFileW(g_logPath, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (h != INVALID_HANDLE_VALUE) {
        DWORD written;
        SetFilePointer(h, 0, 0, FILE_END);
        WriteFile(h, l->buf, (DWORD)l->len, &written, 0);
        CloseHandle(h);
    }
}
static void LogSimple(const char* s) { LINE l; LineBegin(&l); Put(&l, s); LineEnd(&l); }

static void BuildLogPath(void) {
    WCHAR exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(0, exe, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) { g_logPath[0] = 0; return; }
    DWORD slash = n;
    while (slash > 0 && exe[slash - 1] != L'\\' && exe[slash - 1] != L'/') slash--;
    static const WCHAR tail[] = L"blackout.log";
    DWORD i = 0;
    for (i = 0; i < slash && i < MAX_PATH - 16; i++) g_logPath[i] = exe[i];
    for (DWORD j = 0; tail[j]; j++) g_logPath[i++] = tail[j];
    g_logPath[i] = 0;
}

static BOOL Prefix(const WCHAR* p, const WCHAR* tok) {
    while (*tok) { if (*p++ != *tok++) return FALSE; }
    return TRUE;
}

static int ParseIdleSeconds(const WCHAR* cmd) {
    int result = 600;
    for (const WCHAR* p = cmd; *p; p++) {
        if (*p != L'-') continue;
        const WCHAR* q = 0;
        if (Prefix(p, L"-IdleSeconds")) q = p + 12;
        else if (Prefix(p, L"--idle-seconds")) q = p + 14;
        else if (Prefix(p, L"--idle")) q = p + 6;
        if (!q) continue;
        while (*q == L' ' || *q == L'\t') q++;
        int v = 0; BOOL any = FALSE;
        while (*q >= L'0' && *q <= L'9') {
            any = TRUE;
            if (v < 10000000) v = v * 10 + (int)(*q - L'0');
            q++;
        }
        if (any && v >= 1) result = v;
    }
    return result;
}

static void InitDpi(const char** modeOut) {
    if (SetProcessDpiAwarenessContext((DPI_AWARENESS_CONTEXT)-4)) { *modeOut = "per-monitor-v2"; return; }
    if (SetProcessDPIAware()) { *modeOut = "system-aware"; return; }
    *modeOut = "unchanged";
}

static LRESULT CALLBACK KbProc(int nCode, WPARAM wp, LPARAM lp) {
    if (nCode >= 0) g_lastInput = GetTickCount64();
    return CallNextHookEx(g_hookKb, nCode, wp, lp);
}
static LRESULT CALLBACK MsProc(int nCode, WPARAM wp, LPARAM lp) {
    if (nCode >= 0) g_lastInput = GetTickCount64();
    return CallNextHookEx(g_hookMs, nCode, wp, lp);
}

static BOOL AbsLe(int a, int b, int tol) { int d = a - b; if (d < 0) d = -d; return d <= tol; }

static BOOL FullscreenForeground(void) {
    HWND h = GetForegroundWindow();
    if (!h || h == g_hwnd) return FALSE;
    RECT r;
    if (!GetWindowRect(h, &r)) return FALSE;
    HMONITOR mon = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi;
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return FALSE;
    RECT m = mi.rcMonitor;
    return AbsLe(r.left, m.left, 2) && AbsLe(r.top, m.top, 2) && AbsLe(r.right, m.right, 2) && AbsLe(r.bottom, m.bottom, 2);
}

static void PositionOverlay(BOOL show) {
    int x = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int w = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int h = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    UINT flags = SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : 0);
    SetWindowPos(g_hwnd, HWND_TOPMOST, x, y, w, h, flags);
    if (show) { InvalidateRect(g_hwnd, 0, TRUE); UpdateWindow(g_hwnd); }
}

static void LogRect(const char* tag) {
    LINE l; LineBegin(&l); Put(&l, tag);
    Put(&l, "rect=");
    PutInt(&l, GetSystemMetrics(SM_XVIRTUALSCREEN)); Put(&l, ",");
    PutInt(&l, GetSystemMetrics(SM_YVIRTUALSCREEN)); Put(&l, " ");
    PutInt(&l, GetSystemMetrics(SM_CXVIRTUALSCREEN)); Put(&l, "x");
    PutInt(&l, GetSystemMetrics(SM_CYVIRTUALSCREEN));
    LineEnd(&l);
}

static void ShowOverlay(void) {
    g_shown = TRUE;
    PositionOverlay(TRUE);
    ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);
    SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED);
    LogRect("shown ");
}

static void HideOverlay(void) {
    g_shown = FALSE;
    ShowWindow(g_hwnd, SW_HIDE);
    SetThreadExecutionState(ES_CONTINUOUS);
    LogSimple("hidden");
}

static void Evaluate(void) {
    ULONGLONG idle = GetTickCount64() - g_lastInput;
    if (FullscreenForeground()) idle = 0;
    if (!g_shown) {
        if (idle >= g_idleMs) ShowOverlay();
    } else {
        if (idle < g_idleMs) HideOverlay();
        else PositionOverlay(TRUE);
    }
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_TIMER:
        Evaluate();
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC hdc = BeginPaint(hwnd, &ps);
        RECT rc;
        GetClientRect(hwnd, &rc);
        FillRect(hdc, &rc, (HBRUSH)GetStockObject(BLACK_BRUSH));
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_DISPLAYCHANGE:
    case WM_DPICHANGED:
        if (g_shown) PositionOverlay(TRUE);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static int Run(void) {
    int idleSec = ParseIdleSeconds(GetCommandLineW());
    g_idleMs = (ULONGLONG)idleSec * 1000ULL;
    BuildLogPath();

    HANDLE mtx = CreateMutexW(0, TRUE, L"Global\\DshBlackoutOverlay");
    if (!mtx) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) { CloseHandle(mtx); return 0; }

    const char* dpiMode = "unknown";
    InitDpi(&dpiMode);
    g_lastInput = GetTickCount64();

    HINSTANCE hInst = GetModuleHandleW(0);
    WNDCLASSEXW wc;
    __stosb((unsigned char*)&wc, 0, sizeof(wc));
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.lpszClassName = L"DshBlackoutOverlayClass";
    if (!RegisterClassExW(&wc)) { LogSimple("RegisterClassEx failed"); CloseHandle(mtx); return 3; }

    g_hookKb = SetWindowsHookExW(WH_KEYBOARD_LL, KbProc, hInst, 0);
    g_hookMs = SetWindowsHookExW(WH_MOUSE_LL, MsProc, hInst, 0);
    if (!g_hookKb || !g_hookMs) {
        LINE l; LineBegin(&l); Put(&l, "hook install FAILED err="); PutInt(&l, GetLastError()); LineEnd(&l);
        if (g_hookKb) UnhookWindowsHookEx(g_hookKb);
        if (g_hookMs) UnhookWindowsHookEx(g_hookMs);
        CloseHandle(mtx);
        return 2;
    }

    int x = GetSystemMetrics(SM_XVIRTUALSCREEN);
    int y = GetSystemMetrics(SM_YVIRTUALSCREEN);
    int w = GetSystemMetrics(SM_CXVIRTUALSCREEN);
    int h = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    DWORD exStyle = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    g_hwnd = CreateWindowExW(exStyle, L"DshBlackoutOverlayClass", L"DSH blackout", WS_POPUP, x, y, w, h, 0, 0, hInst, 0);
    if (!g_hwnd) { LogSimple("CreateWindowEx failed"); UnhookWindowsHookEx(g_hookKb); UnhookWindowsHookEx(g_hookMs); CloseHandle(mtx); return 4; }

    {
        LINE l; LineBegin(&l);
        Put(&l, "start native idle="); PutInt(&l, idleSec);
        Put(&l, " dpi="); Put(&l, dpiMode);
        Put(&l, " bounds="); PutInt(&l, x); Put(&l, ","); PutInt(&l, y); Put(&l, " "); PutInt(&l, w); Put(&l, "x"); PutInt(&l, h);
        Put(&l, " hwnd="); PutInt(&l, (long long)(LONG_PTR)g_hwnd); Put(&l, " hooks ok");
        LineEnd(&l);
    }

    if (SetTimer(g_hwnd, 1, 150, 0) == 0) { LogSimple("SetTimer failed"); DestroyWindow(g_hwnd); UnhookWindowsHookEx(g_hookKb); UnhookWindowsHookEx(g_hookMs); CloseHandle(mtx); return 5; }

    // Give pages back to the OS after startup allocations (Task Manager private working set drops to the floor).
    K32EmptyWorkingSet(GetCurrentProcess());

    MSG msg;
    while (GetMessageW(&msg, 0, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_shown) SetThreadExecutionState(ES_CONTINUOUS);
    KillTimer(g_hwnd, 1);
    UnhookWindowsHookEx(g_hookKb);
    UnhookWindowsHookEx(g_hookMs);
    DestroyWindow(g_hwnd);
    LogSimple("exit");
    CloseHandle(mtx);
    return 0;
}

void __stdcall EntryPoint(void) {
    int rc = Run();
#ifdef _DEBUG
    ExitProcess((UINT)rc);
#else
    ExitProcess((UINT)rc);
#endif
}
