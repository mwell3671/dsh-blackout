# Changelog

## v2.0.0 (2026-12-17)

- 用纯 C + Win32 API 重写，不链接 CRT、不依赖 .NET / PowerShell。
- 可执行文件 9,216 字节；任务管理器内存约 0.05–0.24 MB，总工作集低于 1 MB。
- 保留全部功能：低级键鼠钩子真实空闲判定、全屏应用让路、Per-Monitor DPI V2 精确铺满、任意输入恢复、单实例互斥。

## v1.0.0 (2026-12-17)

- 初版：C# / .NET Framework WinExe，纯 Win32 P/Invoke 调用，无 WinForms。
- 可执行文件 12,800 字节；总工作集约 15.5 MB，私有内存约 9.4 MB。

