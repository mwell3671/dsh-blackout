// dsh-blackout - tiny native Win32 screen blackout overlay (no CRT, no .NET).
// v2.1: dims the internal panel backlight via a short-lived WMI helper mode, hides the cursor while covered.
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include <windows.h>
#include <objbase.h>
#include <oleauto.h>
#include <wbemidl.h>
#include <intrin.h>

#pragma comment(linker, "/ENTRY:EntryPoint")
#pragma comment(linker, "/NODEFAULTLIB")

#define PH_HIDDEN 0
#define PH_DIM_PENDING 1
#define PH_SHOWN 2
#define PH_RESTORE_PENDING 3
#define HELPER_TIMEOUT_MS 4000

static HHOOK g_hookKb = 0;
static HHOOK g_hookMs = 0;
static HWND g_hwnd = 0;
static ULONGLONG g_lastInput = 0;
static ULONGLONG g_idleMs = 600000ULL;
static BOOL g_shown = FALSE;
static BOOL g_holding = FALSE;
static HWND g_heldHwnd = 0;
static int g_phase = PH_HIDDEN;
static HANDLE g_child = 0;
static ULONGLONG g_childStart = 0;
static WCHAR g_exePath[MAX_PATH];
static WCHAR g_logPath[MAX_PATH];
static WCHAR g_statePath[MAX_PATH];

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
static void LogWide(const char* tag, const WCHAR* w) {
    char buf[300]; int n = WideCharToMultiByte(CP_ACP, 0, w, -1, buf, sizeof(buf), 0, 0);
    LINE l; LineBegin(&l); Put(&l, tag); if (n > 0) Put(&l, buf); LineEnd(&l);
}

static void BuildPaths(void) {
    DWORD n = GetModuleFileNameW(0, g_exePath, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) { g_exePath[0] = 0; g_logPath[0] = 0; g_statePath[0] = 0; return; }
    DWORD slash = n;
    while (slash > 0 && g_exePath[slash - 1] != L'\\' && g_exePath[slash - 1] != L'/') slash--;
    static const WCHAR tailLog[] = L"blackout.log";
    static const WCHAR tailState[] = L"blackout.brightness";
    DWORD i = 0;
    for (i = 0; i < slash && i < MAX_PATH - 32; i++) { g_logPath[i] = g_exePath[i]; g_statePath[i] = g_exePath[i]; }
    DWORD base = i;
    for (DWORD j = 0; tailLog[j]; j++) g_logPath[i++] = tailLog[j];
    g_logPath[i] = 0;
    i = base;
    for (DWORD j = 0; tailState[j]; j++) g_statePath[i++] = tailState[j];
    g_statePath[i] = 0;
}

static BOOL Prefix(const WCHAR* p, const WCHAR* tok) {
    while (*tok) { if (*p++ != *tok++) return FALSE; }
    return TRUE;
}
static BOOL HasArg(const WCHAR* cmd, const WCHAR* token) {
    for (const WCHAR* p = cmd; *p; p++) if (Prefix(p, token)) return TRUE;
    return FALSE;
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

// ---------------------------------------------------------------------------
// Persisted original brightness (only exists while we have dimmed the panel)
// ---------------------------------------------------------------------------
static BOOL WriteState(int value) {
    char buf[24]; int n = 0; char tmp[12]; int tn = 0;
    int v = value;
    if (v <= 0) tmp[tn++] = '0';
    else { while (v > 0) { tmp[tn++] = (char)('0' + (v % 10)); v /= 10; } }
    while (tn > 0) buf[n++] = tmp[--tn];
    buf[n++] = '\r'; buf[n++] = '\n';
    HANDLE h = CreateFileW(g_statePath, GENERIC_WRITE, FILE_SHARE_READ, 0, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    DWORD written = 0;
    BOOL ok = WriteFile(h, buf, (DWORD)n, &written, 0);
    CloseHandle(h);
    return ok && written == (DWORD)n;
}
static BOOL ReadState(int* out) {
    HANDLE h = CreateFileW(g_statePath, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, 0, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, 0);
    if (h == INVALID_HANDLE_VALUE) return FALSE;
    char buf[32]; DWORD n = 0;
    BOOL ok = ReadFile(h, buf, sizeof(buf) - 1, &n, 0);
    CloseHandle(h);
    if (!ok || n == 0) return FALSE;
    int val = 0; BOOL any = FALSE;
    for (DWORD i = 0; i < n; i++) {
        char c = buf[i];
        if (c >= '0' && c <= '9') { any = TRUE; val = val * 10 + (c - '0'); if (val > 1000) return FALSE; }
        else if (any) break;
    }
    if (!any || val < 0 || val > 100) return FALSE;
    *out = val;
    return TRUE;
}
static BOOL StateExists(void) { return GetFileAttributesW(g_statePath) != INVALID_FILE_ATTRIBUTES; }
static void DeleteState(void) { DeleteFileW(g_statePath); }

// ---------------------------------------------------------------------------
// WMI brightness helper (runs in a short-lived child process; not in the resident parent)
// ---------------------------------------------------------------------------
static void LogBrightnessFail(const char* tag, HRESULT hr);
static void VarInit(VARIANT* v) { __stosb((unsigned char*)v, 0, sizeof(VARIANT)); }

static int VariantAsInt(VARIANT* v) {
    switch (v->vt) {
    case VT_UI1: return (int)v->bVal;
    case VT_I1: return (int)v->cVal;
    case VT_UI2: return (int)v->uiVal;
    case VT_I2: return (int)v->iVal;
    case VT_UI4: return (int)v->ulVal;
    case VT_I4: return (int)v->lVal;
    case VT_UINT: return (int)v->uintVal;
    case VT_INT: return (int)v->intVal;
    }
    return -1;
}

static int GetPropInt(IWbemClassObject* obj, const WCHAR* name) {
    VARIANT v; VarInit(&v);
    HRESULT hr = obj->lpVtbl->Get(obj, name, 0, &v, 0, 0);
    int result = -1;
    if (SUCCEEDED(hr)) result = VariantAsInt(&v);
    VariantClear(&v);
    return result;
}

static IWbemClassObject* QueryFirst(IWbemServices* svc, const WCHAR* wql) {
    BSTR lang = SysAllocString(L"WQL");
    BSTR query = SysAllocString(wql);
    IEnumWbemClassObject* en = 0;
    HRESULT hr = E_OUTOFMEMORY;
    if (lang && query) hr = svc->lpVtbl->ExecQuery(svc, lang, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, 0, &en);
    if (lang) SysFreeString(lang);
    if (query) SysFreeString(query);
    if (FAILED(hr) || !en) return 0;
    IWbemClassObject* obj = 0; ULONG ret = 0;
    en->lpVtbl->Next(en, WBEM_INFINITE, 1, &obj, &ret);
    en->lpVtbl->Release(en);
    if (ret == 1 && obj) return obj;
    if (obj) obj->lpVtbl->Release(obj);
    return 0;
}

static int WmiReadBrightness(IWbemServices* svc) {
    IWbemClassObject* obj = QueryFirst(svc, L"SELECT CurrentBrightness FROM WmiMonitorBrightness");
    if (!obj) return -1;
    int cur = GetPropInt(obj, L"CurrentBrightness");
    obj->lpVtbl->Release(obj);
    return cur;
}

static HRESULT WmiSetBrightness(IWbemServices* svc, int value) {
    IWbemClassObject* obj = QueryFirst(svc, L"SELECT * FROM WmiMonitorBrightnessMethods");
    if (!obj) return E_FAIL;
    VARIANT path; VarInit(&path);
    HRESULT hr = obj->lpVtbl->Get(obj, L"__PATH", 0, &path, 0, 0);
    if (FAILED(hr) || path.vt != VT_BSTR || !path.bstrVal) { LogBrightnessFail("set: get __PATH", hr); obj->lpVtbl->Release(obj); VariantClear(&path); return E_FAIL; }

    BSTR clsPath = SysAllocString(L"WmiMonitorBrightnessMethods");
    IWbemClassObject* cls = 0;
    hr = E_OUTOFMEMORY;
    if (clsPath) hr = svc->lpVtbl->GetObject(svc, clsPath, 0, 0, &cls, 0);
    if (clsPath) SysFreeString(clsPath);
    if (FAILED(hr) || !cls) { LogBrightnessFail("set: GetObject class", hr); obj->lpVtbl->Release(obj); VariantClear(&path); return FAILED(hr) ? hr : E_FAIL; }

    IWbemClassObject* sig = 0;
    hr = cls->lpVtbl->GetMethod(cls, L"WmiSetBrightness", 0, &sig, 0);
    cls->lpVtbl->Release(cls);
    if (FAILED(hr) || !sig) { LogBrightnessFail("set: GetMethod signature", hr); obj->lpVtbl->Release(obj); VariantClear(&path); return FAILED(hr) ? hr : E_FAIL; }
    IWbemClassObject* inParams = 0;
    hr = sig->lpVtbl->SpawnInstance(sig, 0, &inParams);
    sig->lpVtbl->Release(sig);
    if (FAILED(hr) || !inParams) { LogBrightnessFail("set: SpawnInstance", hr); obj->lpVtbl->Release(obj); VariantClear(&path); return FAILED(hr) ? hr : E_FAIL; }

    VARIANT v; VarInit(&v);
    v.vt = VT_I4; v.lVal = 1;
    hr = inParams->lpVtbl->Put(inParams, L"Timeout", 0, &v, 0);
    if (SUCCEEDED(hr)) {
        VarInit(&v);
        v.vt = VT_UI1; v.bVal = (BYTE)(value < 0 ? 0 : (value > 100 ? 100 : value));
        hr = inParams->lpVtbl->Put(inParams, L"Brightness", 0, &v, 0);
    }
    if (FAILED(hr)) LogBrightnessFail("set: Put params", hr);
    BSTR method = SysAllocString(L"WmiSetBrightness");
    if (SUCCEEDED(hr) && method) { hr = svc->lpVtbl->ExecMethod(svc, path.bstrVal, method, 0, 0, inParams, 0, 0); if (FAILED(hr)) LogBrightnessFail("set: ExecMethod", hr); }
    if (method) SysFreeString(method);
    inParams->lpVtbl->Release(inParams);
    VariantClear(&path);
    obj->lpVtbl->Release(obj);
    return hr;
}

static HRESULT WmiConnect(IWbemServices** out, BOOL* comInited) {
    *out = 0; *comInited = FALSE;
    HRESULT hr = CoInitializeEx(0, COINIT_MULTITHREADED);
    if (FAILED(hr)) return hr;
    *comInited = TRUE;
    CoInitializeSecurity(0, -1, 0, 0, RPC_C_AUTHN_LEVEL_DEFAULT, RPC_C_IMP_LEVEL_IMPERSONATE, 0, EOAC_NONE, 0);
    IWbemLocator* loc = 0;
    hr = CoCreateInstance(&CLSID_WbemLocator, 0, CLSCTX_INPROC_SERVER, &IID_IWbemLocator, (void**)&loc);
    if (FAILED(hr) || !loc) return hr;
    BSTR ns = SysAllocString(L"ROOT\\WMI");
    hr = E_OUTOFMEMORY;
    if (ns) hr = loc->lpVtbl->ConnectServer(loc, ns, 0, 0, 0, 0, 0, 0, out);
    if (ns) SysFreeString(ns);
    loc->lpVtbl->Release(loc);
    if (FAILED(hr) || !*out) return FAILED(hr) ? hr : E_FAIL;
    CoSetProxyBlanket((IUnknown*)(*out), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, 0, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, 0, EOAC_NONE);
    return S_OK;
}
static void WmiDisconnect(IWbemServices* svc, BOOL comInited) {
    if (svc) svc->lpVtbl->Release(svc);
    if (comInited) CoUninitialize();
}

static void LogBrightnessFail(const char* tag, HRESULT hr) {
    LINE l; LineBegin(&l); Put(&l, tag); Put(&l, " hr="); PutInt(&l, (long long)(int)hr); LineEnd(&l);
}

static int BrightnessDim(void) {
    IWbemServices* svc = 0; BOOL com = FALSE;
    HRESULT hr = WmiConnect(&svc, &com);
    if (FAILED(hr) || !svc) { LogBrightnessFail("brightness dim failed: WMI connect", hr); if (com) CoUninitialize(); return 1; }
    int orig = WmiReadBrightness(svc);
    if (orig < 0) { LogSimple("brightness dim failed: read original"); WmiDisconnect(svc, com); return 2; }
    if (!WriteState(orig)) { DWORD e = GetLastError(); LINE l; LineBegin(&l); Put(&l, "brightness dim aborted: cannot write state err="); PutInt(&l, (long long)e); LineEnd(&l); LogWide("state_path=", g_statePath); WmiDisconnect(svc, com); return 3; }
    hr = WmiSetBrightness(svc, 0);
    if (FAILED(hr)) {
        LogBrightnessFail("brightness dim failed: set", hr);
        DeleteState();
        WmiDisconnect(svc, com);
        return 4;
    }
    int now = WmiReadBrightness(svc);
    LINE l; LineBegin(&l); Put(&l, "brightness dimmed orig="); PutInt(&l, orig); Put(&l, " target=0 readback="); PutInt(&l, now); LineEnd(&l);
    WmiDisconnect(svc, com);
    return 0;
}

static int BrightnessRestore(void) {
    int saved = -1;
    if (!ReadState(&saved)) { LogSimple("brightness restore skipped: no state"); return 0; }
    IWbemServices* svc = 0; BOOL com = FALSE;
    HRESULT hr = WmiConnect(&svc, &com);
    if (FAILED(hr) || !svc) { LogBrightnessFail("brightness restore failed: WMI connect", hr); if (com) CoUninitialize(); return 1; }
    int cur = WmiReadBrightness(svc);
    if (cur < 0) { LogSimple("brightness restore failed: read current"); WmiDisconnect(svc, com); return 2; }
    if (cur > 0) {
        LINE l; LineBegin(&l); Put(&l, "brightness restore skipped: current="); PutInt(&l, cur); Put(&l, " saved="); PutInt(&l, saved); Put(&l, " (manual change)"); LineEnd(&l);
        DeleteState();
        WmiDisconnect(svc, com);
        return 0;
    }
    if (saved == 0) {
        LogSimple("brightness restored: original was already 0");
        DeleteState();
        WmiDisconnect(svc, com);
        return 0;
    }
    hr = WmiSetBrightness(svc, saved);
    if (FAILED(hr)) { LogBrightnessFail("brightness restore failed: set", hr); WmiDisconnect(svc, com); return 4; }
    int now = WmiReadBrightness(svc);
    {
        LINE l; LineBegin(&l); Put(&l, "brightness restored="); PutInt(&l, saved); Put(&l, " readback="); PutInt(&l, now); LineEnd(&l);
    }
    DeleteState();
    WmiDisconnect(svc, com);
    return 0;
}

// ---------------------------------------------------------------------------
// Parent process: single instance, hooks, overlay window
// ---------------------------------------------------------------------------
static HANDLE SpawnHelper(const WCHAR* arg) {
    WCHAR cmd[MAX_PATH * 2 + 64];
    DWORD i = 0;
    cmd[i++] = L'"';
    for (DWORD j = 0; g_exePath[j] && i < MAX_PATH * 2 + 20; j++) cmd[i++] = g_exePath[j];
    cmd[i++] = L'"';
    cmd[i++] = L' ';
    for (DWORD j = 0; arg[j] && i < MAX_PATH * 2 + 60; j++) cmd[i++] = arg[j];
    cmd[i] = 0;
    STARTUPINFOW si;
    __stosb((unsigned char*)&si, 0, sizeof(si));
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi;
    __stosb((unsigned char*)&pi, 0, sizeof(pi));
    if (!CreateProcessW(g_exePath, cmd, 0, 0, FALSE, 0, 0, 0, &si, &pi)) return 0;
    CloseHandle(pi.hThread);
    return pi.hProcess;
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

static BOOL WStrEqI(const WCHAR* a, const WCHAR* b) {
    while (*a && *b) {
        WCHAR ca = *a++, cb = *b++;
        if (ca >= L'A' && ca <= L'Z') ca = (WCHAR)(ca + 32);
        if (cb >= L'A' && cb <= L'Z') cb = (WCHAR)(cb + 32);
        if (ca != cb) return FALSE;
    }
    return *a == 0 && *b == 0;
}

static BOOL GetProcBaseName(HWND h, WCHAR* out, DWORD cch) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (!pid) return FALSE;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return FALSE;
    WCHAR full[MAX_PATH];
    DWORD n = MAX_PATH;
    BOOL ok = QueryFullProcessImageNameW(p, 0, full, &n);
    CloseHandle(p);
    if (!ok) return FALSE;
    DWORD start = 0;
    for (DWORD i = 0; i < n; i++) if (full[i] == L'\\' || full[i] == L'/') start = i + 1;
    DWORD i = 0;
    for (; start + i < n && i < cch - 1; i++) out[i] = full[start + i];
    out[i] = 0;
    return TRUE;
}

// The shell desktop (Progman / WorkerW), taskbar and secure lock/logon windows cover the whole monitor
// but are not full-screen applications. Treating them as such would suppress the overlay forever
// whenever the desktop or lock screen happened to be the foreground window.
static BOOL IsShellOrLockWindow(HWND h) {
    if (!h) return TRUE;
    if (h == GetShellWindow()) return TRUE;
    WCHAR cls[64];
    if (GetClassNameW(h, cls, 64)) {
        if (WStrEqI(cls, L"Progman") || WStrEqI(cls, L"WorkerW") || WStrEqI(cls, L"Shell_TrayWnd") ||
            WStrEqI(cls, L"Shell_SecondaryTrayWnd") || WStrEqI(cls, L"ForegroundStaging")) return TRUE;
    }
    WCHAR proc[MAX_PATH];
    if (GetProcBaseName(h, proc, MAX_PATH)) {
        if (WStrEqI(proc, L"LockApp.exe") || WStrEqI(proc, L"LogonUI.exe")) return TRUE;
    }
    return FALSE;
}

static void AppendWideAnsi(LINE* l, const WCHAR* w) {
    char buf[260];
    int n = WideCharToMultiByte(CP_ACP, 0, w, -1, buf, sizeof(buf), 0, 0);
    if (n > 0) Put(l, buf);
}

static void LogHold(const char* tag, HWND h) {
    WCHAR cls[128]; cls[0] = 0;
    GetClassNameW(h, cls, 128);
    WCHAR proc[MAX_PATH]; proc[0] = 0;
    GetProcBaseName(h, proc, MAX_PATH);
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    LINE l; LineBegin(&l);
    Put(&l, tag); Put(&l, " class="); AppendWideAnsi(&l, cls);
    Put(&l, " proc="); AppendWideAnsi(&l, proc);
    Put(&l, " pid="); PutInt(&l, (long long)pid);
    LineEnd(&l);
}

static BOOL IsFullscreenAppWindow(HWND h) {
    if (!h || h == g_hwnd) return FALSE;
    if (IsShellOrLockWindow(h)) return FALSE;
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

static void CloseChildHandle(void) {
    if (g_child) { CloseHandle(g_child); g_child = 0; }
}
static BOOL ChildFinished(void) {
    if (!g_child) return TRUE;
    DWORD w = WaitForSingleObject(g_child, 0);
    if (w == WAIT_OBJECT_0) { CloseChildHandle(); return TRUE; }
    if (GetTickCount64() - g_childStart > HELPER_TIMEOUT_MS) {
        TerminateProcess(g_child, 1);
        WaitForSingleObject(g_child, 500);
        CloseChildHandle();
        LogSimple("brightness helper timeout");
        return TRUE;
    }
    return FALSE;
}

static void ShowOverlay(void) {
    g_shown = TRUE;
    PositionOverlay(TRUE);
    ShowWindow(g_hwnd, SW_SHOWNOACTIVATE);
    SetCursor(0);
    SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED);
    LogRect("shown ");
    g_phase = PH_DIM_PENDING;
    g_childStart = GetTickCount64();
    g_child = SpawnHelper(L"--brightness-dim");
    if (!g_child) { g_phase = PH_SHOWN; LogSimple("brightness dim spawn failed"); }
}

static void FinishHide(void) {
    CloseChildHandle();
    ShowWindow(g_hwnd, SW_HIDE);
    SetCursor(LoadCursorW(0, IDC_ARROW));
    g_shown = FALSE;
    g_phase = PH_HIDDEN;
    SetThreadExecutionState(ES_CONTINUOUS);
    LogSimple("hidden");
}

static void StartRestore(void) {
    g_phase = PH_RESTORE_PENDING;
    g_childStart = GetTickCount64();
    g_child = SpawnHelper(L"--brightness-restore");
    if (!g_child) {
        // Last-resort synchronous fallback in the parent if a helper cannot be spawned.
        BrightnessRestore();
        FinishHide();
    }
}

static void Evaluate(void) {
    ULONGLONG idle = GetTickCount64() - g_lastInput;
    HWND fg = GetForegroundWindow();
    BOOL fullApp = IsFullscreenAppWindow(fg);
    if (fullApp) {
        if (!g_holding || g_heldHwnd != fg) {
            g_holding = TRUE;
            g_heldHwnd = fg;
            LogHold("hold: fullscreen", fg);
        }
        idle = 0;
    } else if (g_holding) {
        g_holding = FALSE;
        g_heldHwnd = 0;
        LogSimple("hold: released");
    }
    if (!g_shown) {
        if (idle >= g_idleMs) ShowOverlay();
        return;
    }
    if (g_phase == PH_DIM_PENDING) {
        if (!ChildFinished()) return;
        g_phase = PH_SHOWN;
    }
    if (g_phase == PH_SHOWN) {
        if (idle < g_idleMs) { StartRestore(); return; }
        PositionOverlay(TRUE);
        return;
    }
    if (g_phase == PH_RESTORE_PENDING) {
        if (ChildFinished()) FinishHide();
        return;
    }
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_TIMER:
        Evaluate();
        return 0;
    case WM_SETCURSOR:
        if (g_shown) { SetCursor(0); return TRUE; }
        break;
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
    case WM_QUERYENDSESSION:
        return TRUE;
    case WM_ENDSESSION:
        if (wp && g_shown) {
            if (g_child) { WaitForSingleObject(g_child, 3000); CloseChildHandle(); }
            HANDLE h = SpawnHelper(L"--brightness-restore");
            if (h) { WaitForSingleObject(h, 3000); CloseHandle(h); }
        }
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

    HANDLE mtx = CreateMutexW(0, TRUE, L"Global\\DshBlackoutOverlay");
    if (!mtx) return 1;
    if (GetLastError() == ERROR_ALREADY_EXISTS) { CloseHandle(mtx); return 0; }

    // Recover a stale dim from a previous crash / forced kill (only the single instance does this).
    if (StateExists()) {
        LogSimple("stale brightness state found at startup, restoring");
        HANDLE h = SpawnHelper(L"--brightness-restore");
        if (h) { WaitForSingleObject(h, 3000); CloseHandle(h); }
    }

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
        Put(&l, "start native v2.1.1 idle="); PutInt(&l, idleSec);
        Put(&l, " dpi="); Put(&l, dpiMode);
        Put(&l, " bounds="); PutInt(&l, x); Put(&l, ","); PutInt(&l, y); Put(&l, " "); PutInt(&l, w); Put(&l, "x"); PutInt(&l, h);
        Put(&l, " hwnd="); PutInt(&l, (long long)(LONG_PTR)g_hwnd); Put(&l, " hooks ok");
        LineEnd(&l);
    }

    if (SetTimer(g_hwnd, 1, 150, 0) == 0) { LogSimple("SetTimer failed"); DestroyWindow(g_hwnd); UnhookWindowsHookEx(g_hookKb); UnhookWindowsHookEx(g_hookMs); CloseHandle(mtx); return 5; }

    K32EmptyWorkingSet(GetCurrentProcess());

    MSG msg;
    while (GetMessageW(&msg, 0, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (g_shown) {
        if (g_child) { WaitForSingleObject(g_child, 3000); CloseChildHandle(); }
        HANDLE h = SpawnHelper(L"--brightness-restore");
        if (h) { WaitForSingleObject(h, 3000); CloseHandle(h); }
        SetThreadExecutionState(ES_CONTINUOUS);
    }
    KillTimer(g_hwnd, 1);
    UnhookWindowsHookEx(g_hookKb);
    UnhookWindowsHookEx(g_hookMs);
    DestroyWindow(g_hwnd);
    LogSimple("exit");
    CloseHandle(mtx);
    return 0;
}

void __stdcall EntryPoint(void) {
    BuildPaths();
    const WCHAR* cmd = GetCommandLineW();
    int rc;
    if (HasArg(cmd, L"--brightness-dim")) rc = BrightnessDim();
    else if (HasArg(cmd, L"--brightness-restore")) rc = BrightnessRestore();
    else rc = Run();
    ExitProcess((UINT)rc);
}
