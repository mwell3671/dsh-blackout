// dsh-blackout - a tiny screen saver overlay that blanks the screen after N seconds of real keyboard/mouse inactivity.
// Why low-level hooks instead of GetLastInputInfo: some background software injects synthetic input that keeps the
// system idle timer at zero forever, so Windows never powers off the display. LL hooks only see real device input here.
using System;
using System.Diagnostics;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;
using System.Threading;

static class Program
{
    const int WH_KEYBOARD_LL = 13;
    const int WH_MOUSE_LL = 14;
    const int WM_PAINT = 0x000F;
    const int WM_TIMER = 0x0113;
    const int WM_DISPLAYCHANGE = 0x007E;
    const int WM_DPICHANGED = 0x02E0;
    const int WM_DESTROY = 0x0002;
    const uint ES_CONTINUOUS = 0x80000000;
    const uint ES_DISPLAY_REQUIRED = 0x00000001;
    const uint SWP_SHOWWINDOW = 0x0040;
    const uint SWP_NOACTIVATE = 0x0010;
    const int SW_SHOWNOACTIVATE = 4;
    const int SW_HIDE = 0;
    const uint WS_POPUP = 0x80000000;
    const uint WS_EX_TOPMOST = 0x00000008;
    const uint WS_EX_TOOLWINDOW = 0x00000080;
    const uint WS_EX_NOACTIVATE = 0x08000000;
    const int SM_XVIRTUALSCREEN = 76;
    const int SM_YVIRTUALSCREEN = 77;
    const int SM_CXVIRTUALSCREEN = 78;
    const int SM_CYVIRTUALSCREEN = 79;
    const int BLACK_BRUSH = 4;

    delegate IntPtr HookProc(int nCode, IntPtr wParam, IntPtr lParam);
    delegate IntPtr WndProcDelegate(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam);

    [StructLayout(LayoutKind.Sequential)]
    struct RECT { public int Left, Top, Right, Bottom; }

    [StructLayout(LayoutKind.Sequential)]
    struct POINT { public int X, Y; }

    [StructLayout(LayoutKind.Sequential)]
    struct MSG
    {
        public IntPtr hwnd;
        public uint message;
        public UIntPtr wParam;
        public IntPtr lParam;
        public uint time;
        public POINT pt;
        public uint lPrivate;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct WNDCLASSEX
    {
        public uint cbSize;
        public uint style;
        public WndProcDelegate lpfnWndProc;
        public int cbClsExtra;
        public int cbWndExtra;
        public IntPtr hInstance;
        public IntPtr hIcon;
        public IntPtr hCursor;
        public IntPtr hbrBackground;
        [MarshalAs(UnmanagedType.LPWStr)] public string lpszMenuName;
        [MarshalAs(UnmanagedType.LPWStr)] public string lpszClassName;
        public IntPtr hIconSm;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct MONITORINFO
    {
        public int cbSize;
        public RECT rcMonitor;
        public RECT rcWork;
        public uint dwFlags;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct PAINTSTRUCT
    {
        public IntPtr hdc;
        public int fErase;
        public RECT rcPaint;
        public int fRestore;
        public int fIncUpdate;
        [MarshalAs(UnmanagedType.ByValArray, SizeConst = 32)] public byte[] rgbReserved;
    }

    [DllImport("user32.dll", SetLastError = true)] static extern bool SetProcessDpiAwarenessContext(IntPtr value);
    [DllImport("user32.dll", SetLastError = true)] static extern bool SetProcessDPIAware();
    [DllImport("user32.dll", SetLastError = true)] static extern IntPtr SetWindowsHookEx(int idHook, HookProc lpfn, IntPtr hMod, uint dwThreadId);
    [DllImport("user32.dll", SetLastError = true)] static extern bool UnhookWindowsHookEx(IntPtr hhk);
    [DllImport("user32.dll")] static extern IntPtr CallNextHookEx(IntPtr hhk, int nCode, IntPtr wParam, IntPtr lParam);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern IntPtr GetModuleHandle(string name);
    [DllImport("kernel32.dll")] static extern ulong GetTickCount64();
    [DllImport("kernel32.dll")] static extern uint SetThreadExecutionState(uint flags);
    [DllImport("user32.dll")] static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] static extern bool GetWindowRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] static extern IntPtr MonitorFromWindow(IntPtr h, uint flags);
    [DllImport("user32.dll", CharSet = CharSet.Unicode, EntryPoint = "GetMonitorInfoW")] static extern bool GetMonitorInfo(IntPtr hMon, ref MONITORINFO mi);
    [DllImport("user32.dll")] static extern int GetSystemMetrics(int index);
    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern ushort RegisterClassEx(ref WNDCLASSEX wc);
    [DllImport("user32.dll", CharSet = CharSet.Unicode, SetLastError = true)] static extern IntPtr CreateWindowExW(uint exStyle, string className, string title, uint style, int x, int y, int w, int h, IntPtr parent, IntPtr menu, IntPtr inst, IntPtr param);
    [DllImport("user32.dll", SetLastError = true)] static extern bool DestroyWindow(IntPtr h);
    [DllImport("user32.dll")] static extern IntPtr DefWindowProcW(IntPtr h, uint msg, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll")] static extern bool ShowWindow(IntPtr h, int cmd);
    [DllImport("user32.dll", SetLastError = true)] static extern bool SetWindowPos(IntPtr h, IntPtr after, int x, int y, int w, int hgt, uint flags);
    [DllImport("user32.dll")] static extern IntPtr SendMessageW(IntPtr h, uint msg, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
    [DllImport("user32.dll")] static extern IntPtr BeginPaint(IntPtr h, out PAINTSTRUCT ps);
    [DllImport("user32.dll")] static extern bool EndPaint(IntPtr h, ref PAINTSTRUCT ps);
    [DllImport("user32.dll")] static extern bool InvalidateRect(IntPtr h, IntPtr rect, bool erase);
    [DllImport("user32.dll")] static extern bool UpdateWindow(IntPtr h);
    [DllImport("user32.dll")] static extern IntPtr GetDC(IntPtr h);
    [DllImport("user32.dll")] static extern int ReleaseDC(IntPtr h, IntPtr hdc);
    [DllImport("user32.dll")] static extern int FillRect(IntPtr hdc, ref RECT r, IntPtr brush);
    [DllImport("gdi32.dll")] static extern IntPtr GetStockObject(int index);
    [DllImport("user32.dll", SetLastError = true)] static extern UIntPtr SetTimer(IntPtr h, UIntPtr id, uint elapse, IntPtr timerProc);
    [DllImport("user32.dll")] static extern bool KillTimer(IntPtr h, UIntPtr id);
    [DllImport("user32.dll")] static extern int GetMessage(out MSG msg, IntPtr h, uint min, uint max);
    [DllImport("user32.dll")] static extern bool TranslateMessage(ref MSG msg);
    [DllImport("user32.dll")] static extern IntPtr DispatchMessageW(ref MSG msg);
    [DllImport("user32.dll")] static extern void PostQuitMessage(int code);
    [DllImport("user32.dll")] static extern IntPtr SetWindowLongPtrW(IntPtr hWnd, int index, IntPtr newLong);

    static readonly string LogPath = Path.Combine(Path.GetDirectoryName(Assembly.GetExecutingAssembly().Location), "blackout.log");
    static HookProc kbProc;
    static HookProc msProc;
    static WndProcDelegate wndProc;
    static IntPtr hookKb = IntPtr.Zero;
    static IntPtr hookMs = IntPtr.Zero;
    static IntPtr selfHwnd = IntPtr.Zero;
    static long lastRealMs;
    static int idleMs = 600000;
    static bool shown = false;
    static string dpiMode = "unknown";

    static void Log(string message)
    {
        try { File.AppendAllText(LogPath, DateTime.Now.ToString("HH:mm:ss") + " " + message + "\r\n"); } catch { }
    }

    static void Touch() { lastRealMs = (long)GetTickCount64(); }
    static IntPtr KbHook(int n, IntPtr w, IntPtr l) { if (n >= 0) Touch(); return CallNextHookEx(hookKb, n, w, l); }
    static IntPtr MsHook(int n, IntPtr w, IntPtr l) { if (n >= 0) Touch(); return CallNextHookEx(hookMs, n, w, l); }

    static void InitDpi()
    {
        try { if (SetProcessDpiAwarenessContext(new IntPtr(-4))) { dpiMode = "per-monitor-v2"; return; } } catch { }
        try { if (SetProcessDPIAware()) { dpiMode = "system-aware"; return; } } catch { }
        dpiMode = "unchanged";
    }

    static bool FullscreenForeground()
    {
        IntPtr h = GetForegroundWindow();
        if (h == IntPtr.Zero || h == selfHwnd) return false;
        RECT r;
        if (!GetWindowRect(h, out r)) return false;
        IntPtr mon = MonitorFromWindow(h, 2);
        MONITORINFO mi = new MONITORINFO();
        mi.cbSize = Marshal.SizeOf(typeof(MONITORINFO));
        if (!GetMonitorInfo(mon, ref mi)) return false;
        RECT m = mi.rcMonitor;
        return Math.Abs(r.Left - m.Left) <= 2 && Math.Abs(r.Top - m.Top) <= 2 && Math.Abs(r.Right - m.Right) <= 2 && Math.Abs(r.Bottom - m.Bottom) <= 2;
    }

    static void PositionOverlay(bool show)
    {
        int x = GetSystemMetrics(SM_XVIRTUALSCREEN);
        int y = GetSystemMetrics(SM_YVIRTUALSCREEN);
        int w = GetSystemMetrics(SM_CXVIRTUALSCREEN);
        int h = GetSystemMetrics(SM_CYVIRTUALSCREEN);
        uint flags = SWP_NOACTIVATE | (show ? SWP_SHOWWINDOW : 0);
        SetWindowPos(selfHwnd, new IntPtr(-1), x, y, w, h, flags);
        if (show) { InvalidateRect(selfHwnd, IntPtr.Zero, true); UpdateWindow(selfHwnd); }
    }

    static void ShowOverlay()
    {
        shown = true;
        PositionOverlay(true);
        ShowWindow(selfHwnd, SW_SHOWNOACTIVATE);
        SetThreadExecutionState(ES_CONTINUOUS | ES_DISPLAY_REQUIRED);
        Log("shown rect=" + GetSystemMetrics(SM_XVIRTUALSCREEN) + "," + GetSystemMetrics(SM_YVIRTUALSCREEN) + " " + GetSystemMetrics(SM_CXVIRTUALSCREEN) + "x" + GetSystemMetrics(SM_CYVIRTUALSCREEN));
    }

    static void HideOverlay()
    {
        shown = false;
        ShowWindow(selfHwnd, SW_HIDE);
        SetThreadExecutionState(ES_CONTINUOUS);
        Log("hidden");
    }

    static void Evaluate()
    {
        long idle = (long)GetTickCount64() - lastRealMs;
        if (FullscreenForeground()) idle = 0;
        if (!shown && idle >= idleMs) ShowOverlay();
        else if (shown && idle < idleMs) HideOverlay();
        else if (shown) PositionOverlay(true);
    }

    static IntPtr WndProc(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam)
    {
        switch (msg)
        {
            case WM_TIMER:
                Evaluate();
                return IntPtr.Zero;
            case WM_PAINT:
            {
                PAINTSTRUCT ps;
                IntPtr hdc = BeginPaint(hWnd, out ps);
                RECT rc;
                GetClientRect(hWnd, out rc);
                IntPtr brush = GetStockObject(BLACK_BRUSH);
                FillRect(hdc, ref rc, brush);
                EndPaint(hWnd, ref ps);
                return IntPtr.Zero;
            }
            case 0x0014: // WM_ERASEBKGND: background is already solid black from the class brush
                return new IntPtr(1);
            case WM_DISPLAYCHANGE:
            case WM_DPICHANGED:
                if (shown) PositionOverlay(true);
                return IntPtr.Zero;
            case WM_DESTROY:
                PostQuitMessage(0);
                return IntPtr.Zero;
        }
        return DefWindowProcW(hWnd, msg, wParam, lParam);
    }

    static int Main(string[] args)
    {
        AppDomain.CurrentDomain.UnhandledException += delegate(object sender, UnhandledExceptionEventArgs e) { Log("UNHANDLED " + e.ExceptionObject); };
        InitDpi();
        for (int i = 0; i < args.Length; i++)
        {
            string a = args[i];
            if ((a == "-IdleSeconds" || a == "--idle-seconds" || a == "--idle") && i + 1 < args.Length)
            {
                int v;
                if (int.TryParse(args[i + 1], out v) && v >= 1) idleMs = v * 1000;
                i++;
            }
        }

        bool createdNew;
        using (Mutex mtx = new Mutex(true, "Global\\DshBlackoutOverlay", out createdNew))
        {
            if (!createdNew) return 0;
            Log("start exe idle=" + (idleMs / 1000));

            Touch();
            kbProc = KbHook;
            msProc = MsHook;
            IntPtr hInst = GetModuleHandle(null);
            hookKb = SetWindowsHookEx(WH_KEYBOARD_LL, kbProc, hInst, 0);
            hookMs = SetWindowsHookEx(WH_MOUSE_LL, msProc, hInst, 0);
            if (hookKb == IntPtr.Zero || hookMs == IntPtr.Zero)
            {
                Log("hook install FAILED kb=" + hookKb + " ms=" + hookMs + " err=" + Marshal.GetLastWin32Error());
                return 2;
            }

            wndProc = WndProc;
            WNDCLASSEX wc = new WNDCLASSEX();
            wc.cbSize = (uint)Marshal.SizeOf(typeof(WNDCLASSEX));
            wc.style = 0;
            wc.lpfnWndProc = wndProc;
            wc.hInstance = hInst;
            wc.hbrBackground = GetStockObject(BLACK_BRUSH);
            wc.lpszClassName = "DshBlackoutOverlayClass";
            ushort atom = RegisterClassEx(ref wc);
            if (atom == 0) { Log("RegisterClassEx failed err=" + Marshal.GetLastWin32Error()); return 3; }

            int x = GetSystemMetrics(SM_XVIRTUALSCREEN);
            int y = GetSystemMetrics(SM_YVIRTUALSCREEN);
            int w = GetSystemMetrics(SM_CXVIRTUALSCREEN);
            int h = GetSystemMetrics(SM_CYVIRTUALSCREEN);
            uint exStyle = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
            selfHwnd = CreateWindowExW(exStyle, "DshBlackoutOverlayClass", "DSH blackout", WS_POPUP, x, y, w, h, IntPtr.Zero, IntPtr.Zero, hInst, IntPtr.Zero);
            if (selfHwnd == IntPtr.Zero) { Log("CreateWindowEx failed err=" + Marshal.GetLastWin32Error()); return 4; }
            Log("dpi=" + dpiMode + " bounds=" + x + "," + y + " " + w + "x" + h + " hwnd=" + selfHwnd + " hooks ok");

            UIntPtr timerId = new UIntPtr(1);
            if (SetTimer(selfHwnd, timerId, 150, IntPtr.Zero) == UIntPtr.Zero)
            {
                Log("SetTimer failed err=" + Marshal.GetLastWin32Error());
                return 5;
            }

            try
            {
                MSG msg;
                while (GetMessage(out msg, IntPtr.Zero, 0, 0) > 0)
                {
                    TranslateMessage(ref msg);
                    DispatchMessageW(ref msg);
                }
            }
            finally
            {
                if (shown) SetThreadExecutionState(ES_CONTINUOUS);
                KillTimer(selfHwnd, timerId);
                UnhookWindowsHookEx(hookKb);
                UnhookWindowsHookEx(hookMs);
                DestroyWindow(selfHwnd);
                Log("exit");
            }
        }
        return 0;
    }
}
