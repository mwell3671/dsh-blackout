# dsh-blackout

一个极小的 Windows 挂机黑屏工具：**连续 10 分钟没有真人键鼠操作**，就在整个屏幕上盖一层纯黑窗口；按任意键或动鼠标立刻恢复。

最初是为 DeepSeek Harness（DSH）长时间挂机写的：既想让屏幕在没人时别一直亮着（防残影/省背光），又不想让系统真的睡眠或关屏电源（远程控制会掉线、有些机器关屏后唤不醒）。

## 它做什么

- 用 `WH_KEYBOARD_LL` / `WH_MOUSE_LL` 低级钩子统计**真实**键鼠输入，而不是系统空闲计时。
- 无操作达到阈值（默认 600 秒）→ 显示一个无边框、置顶、不抢焦点的纯黑窗口，铺满整个虚拟桌面。
- 任意键鼠输入 → 立即隐藏，恢复原来的画面。
- 当前台是**真正的全屏应用**（独占铺满整个显示器的窗口，如全屏视频、游戏）时不遮盖。最大化的普通窗口不算全屏。
- 显示黑屏期间持有 `ES_DISPLAY_REQUIRED`，不让系统半路熄屏；隐藏后释放。
- 启动时把进程设为 Per-Monitor DPI Aware V2，按物理像素（多屏时是整个虚拟桌面）铺满，不会因 150% 缩放留缝。
- 多个实例自动互斥，只跑一个。
- 不修改显示器亮度，不调用关屏/睡眠 API，不注入、不联网。

## 为什么不用 `GetLastInputInfo` / Windows 自带的"无操作 X 分钟关屏"

在作者的机器上，有后台程序每秒伪造一次输入，`GetLastInputInfo` 永远停在 0.x 秒，Windows 的空闲计时永远到不了阈值。而低级键鼠钩子收不到那类注入输入，只收到真实设备输入，所以能正确判断"人到底在不在"。

## 资源占用（Windows 11，2560×1440，实测）

| 版本 | 工作集 | 私有内存 |
|---|---|---|
| 旧版 PowerShell + WinForms 脚本 | ~98 MB | ~76 MB |
| 本仓库原生 Win32 小程序 (.NET Framework WinExe) | **~15.5 MB** | **~9.5 MB** |

不占用独立显卡显存：不创建 D3D/OpenGL 上下文，纯色窗口交给桌面合成器（DWM）合成。CPU 空闲时接近 0。

## 使用

直接运行仓库里预编译好的 `dist/dsh-blackout.exe`：

```powershell
# 默认 600 秒无操作后黑屏
.\dist\dsh-blackout.exe

# 自定义阈值（秒），例如 5 分钟
.\dist\dsh-blackout.exe -IdleSeconds 300
```

单实例运行，没有托盘图标；要退出请在任务管理器里结束 `dsh-blackout.exe`。

### 开机自启 / 隐藏窗口启动

把 `dist/dsh-blackout.exe` 和 `launcher/dsh-blackout.vbs` 放到同一个目录，让启动文件夹（`Win+R` → `shell:startup`）里的快捷方式指向：

```
wscript.exe //B "完整路径\dsh-blackout.vbs"
```

启动器会用隐藏窗口方式拉起 exe，参数为 `-IdleSeconds 600`。也可以自己给 exe 建快捷方式，它本身是 WinExe，不会弹黑框。

## 构建

需要 Windows 自带的 .NET Framework 4.x（`csc.exe`）。无需安装额外 SDK：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
```

产物在 `dist/dsh-blackout.exe`（约 12.8 KB，源码见 `src/Program.cs`）。

## 文件

```
src/Program.cs             全部源码（纯 Win32 P/Invoke，无 WinForms）
build.ps1                  编译脚本
launcher/dsh-blackout.vbs  隐藏窗口启动器（600 秒阈值）
dist/dsh-blackout.exe      预编译产物
blackout.log               运行时日志，与 exe 同目录，只记录启动/显示/隐藏/退出
```

## 限制

- 仅支持 Windows 10 1703+ / Windows 11（用到了 `SetProcessDpiAwarenessContext`，失败会回退）。
- 纯黑窗口会遮住远程桌面的画面（远程操作仍可唤醒并看到桌面）；如果远程软件配置了独立虚拟显示器，则不影响远程端。
- 它是"盖黑布"，不是切断显示器电源/背光，所以面板背光仍然亮着（LCD 几乎不发热也不老化像素；OLED 仍建议用显示器自己的关屏）。
- 多屏时覆盖整个虚拟桌面；只要前台是占满任意一块显示器的全屏窗口，就不遮盖。

## License

MIT
