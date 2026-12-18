# dsh-blackout

> 当前版本：**v2.1.1**（纯 C + Win32 无 CRT；黑屏时硬件背光降到最低并隐藏鼠标；修复桌面/锁屏被误判为全屏应用）。历史版本见 [Releases](https://github.com/mwell3671/dsh-blackout/releases)：v1.0.0 为 C#/.NET 初版，v2.0.0 为初版纯 C 重写，v2.1.0 加入 WMI 亮度与隐藏光标。

一个极小的 Windows 挂机黑屏工具：**连续 10 分钟没有真人键鼠操作**，就在整个屏幕上盖一层纯黑窗口；按任意键或动鼠标立刻恢复。用纯 C + Win32 API 编写，不依赖 .NET / PowerShell / CRT 运行时。

最初是为 DeepSeek Harness（DSH）长时间挂机写的：既想让屏幕在没人时别一直亮着（防残影、省背光），又不想让系统真的睡眠或关屏电源（远程控制会掉线、有些机器关屏后唤不醒）。

## 它做什么

- 用 `WH_KEYBOARD_LL` / `WH_MOUSE_LL` 低级钩子统计**真实**键鼠输入，而不是系统空闲计时。
- 无操作达到阈值（默认 600 秒）→ 显示一个无边框、置顶、不抢焦点的纯黑窗口，铺满整个虚拟桌面。
- 任意键鼠输入 → 先还原背光亮度，再撤掉黑屏罩，恢复原来的画面。
- 黑屏罩显示后通过一个**短时 WMI 辅助进程**把内置屏背光亮度降到 **0**；隐藏时恢复原亮度（不覆盖期间你自己按 Fn 改过的新亮度）。原亮度写在同目录 `blackout.brightness`，正常唤醒/退出即删除；若主进程被强杀，下次启动会自动按它恢复。
- 黑屏期间**隐藏鼠标指针**（包括系统忙光标的蓝色转圈）；唤醒后恢复系统原来的指针。
- 当前台是**真正的全屏应用**（独占铺满整个显示器的窗口，如全屏视频、游戏）时不遮盖。最大化的普通窗口不算全屏；桌面（`Progman`/`WorkerW`）、任务栏、锁屏/登录界面也不算全屏应用。
- 被真实全屏应用挡住空闲计时时，只在状态变化时写日志：`hold: fullscreen class=… proc=… pid=…` / `hold: released`，方便排查为什么某次没有黑屏。
- 显示黑屏期间持有 `ES_DISPLAY_REQUIRED`，不让系统半路熄屏；隐藏后释放。
- 启动时把进程设为 Per-Monitor DPI Aware V2，按物理像素铺满（多屏时是整个虚拟桌面），不会因缩放留缝。
- 多个实例自动互斥，只跑一个。
- 不修改显示器亮度，不调用关屏/睡眠 API，不注入、不联网。

## 为什么不用 `GetLastInputInfo` / Windows 自带的"无操作 X 分钟关屏"

在作者的机器上，有后台程序每秒伪造一次输入，`GetLastInputInfo` 永远停在 0.x 秒，Windows 的空闲计时永远到不了阈值。低级键鼠钩子收不到那类注入输入，只收到真实设备输入，所以能正确判断"人到底在不在"。

## 资源占用（Windows 11，2560×1440，实测）

> 下表原生版数据是 v2.0.0（9 KB）的实测；v2.1.x（v2.1.1 为 17,920 字节）新增的 WMI 亮度辅助只在黑屏/唤醒瞬间作为子进程运行并随即退出，不常驻；v2.1 主进程隐藏待机实测工作集约 0.22–0.27 MB、私有提交约 1.15 MB。

| 版本 | 总工作集 | 任务管理器"内存"列（私有工作集） | 私有提交 |
|---|---|---|---|
| PowerShell + WinForms 脚本 | ~98 MB | — | ~76 MB |
| .NET Framework WinExe | ~15.5 MB | 约 8–9 MB | ~9.4 MB |
| **v2.0.0：纯 C + 无 CRT 原生 exe**（刚启动、隐藏待机） | **~0.20 MB** | **~0.05 MB** | ~1.06 MB |
| 同上（黑屏罩显示中，短时实测） | **~0.77–0.79 MB** | **~0.23 MB** | ~1.07 MB |
| 同上（连续挂机约 11.5 小时后） | ~5.9 MB | ~0.6 MB | ~1.18 MB |

- v2.0.0 可执行文件 9 KB（9,216 字节）；v2.1.0 加入 WMI 亮度辅助后为 16 KB（16,384 字节）；v2.1.1 加入壳层排除与诊断后为 17,920 字节。
- 没有 CLR、没有 CRT、没有 GDI+；进程只加载 Windows 系统 DLL，退出时不驻留任何后台服务。
- 上表 v2.0.0 的前两行原生版数据是启动初期快照；长时间运行后总工作集会被 Windows 页面调度抬高（实测挂机约 11.5 小时、其中黑屏显示约 10.5 小时后总工作集约 5.9 MB），但任务管理器"内存"列（私有工作集）仍约 0.6 MB，低于 1 MB。总工作集不应被当作硬上限。
- 私有提交内存（commit）的进程基线约 1.0–1.2 MB，不是 1 MiB 硬上限。
- 不占用独立显卡显存：不创建 D3D/OpenGL 上下文，纯色窗口交给桌面合成器（DWM）合成。隐藏待机时 CPU 接近 0；黑屏显示期间每 150 ms 重绘一次，10.5 小时累计约 75 秒单核 CPU 时间（平均约 0.18% 单核）。

## 使用

从 [Releases](https://github.com/mwell3671/dsh-blackout/releases) 下载预编译的 `dsh-blackout.exe`（或按下方「构建」在本机生成 `dist\dsh-blackout.exe`），然后：

```powershell
# 默认 600 秒无操作后黑屏
.\dist\dsh-blackout.exe

# 自定义阈值（秒），例如 5 分钟
.\dist\dsh-blackout.exe -IdleSeconds 300
```

单实例运行，没有托盘图标；要退出请在任务管理器里结束 `dsh-blackout.exe`。支持 Windows 10 1703+ / Windows 11。

### 开机自启 / 隐藏窗口启动

把 `dsh-blackout.exe` 和 `launcher/dsh-blackout.vbs` 放到同一个目录，让启动文件夹（`Win+R` → `shell:startup`）里的快捷方式指向：

```
wscript.exe //B "完整路径\dsh-blackout.vbs"
```

启动器会用隐藏窗口方式拉起 exe，参数为 `-IdleSeconds 600`。也可以直接给 exe 建快捷方式，它是 GUI 子系统程序，不会弹控制台窗口。

## 构建

需要 MSVC（Visual Studio Build Tools 的 C++ 桌面工作负载，MSVC v143 + Windows SDK）和 PowerShell。`build.ps1` 会通过 `vswhere` 自动定位，不写死路径：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1
```

编译参数：`cl /O1 /Os /GS- /Zl`；链接：`/SUBSYSTEM:WINDOWS /ENTRY:EntryPoint /NODEFAULTLIB /OPT:REF /OPT:ICF`，导入 `kernel32.lib user32.lib gdi32.lib ole32.lib oleaut32.lib wbemuuid.lib`。没有 C 运行时启动代码：入口点是自定义的 `EntryPoint`，所有字符串、整数格式化、日志写入都是手写的最小实现。

## 文件

```
src/dsh-blackout.c          全部源码（纯 C + Win32 API，约 23 KB）
build.ps1                   MSVC 编译脚本
launcher/dsh-blackout.vbs   隐藏窗口启动器（600 秒阈值）
dist/                       本机构建输出目录（不纳入版本控制；预编译 exe 见 Releases 附件）
blackout.log                运行时日志，与 exe 同目录，记录启动/显示/亮度/隐藏/退出（ANSI 文本）
blackout.brightness         仅黑屏降亮度期间存在的原亮度状态文件；唤醒/退出后自动删除
```

## 限制

- 仅支持 Windows。
- 背光亮度通过 WMI (`root/WMI`, `WmiMonitorBrightnessMethods`) 控制，只作用于系统支持的内置屏；外接显示器不调。本机实测可设到 0 并读回 0；若某些面板在 0 档仍有余辉，WMI 无法再低。
- 若主进程被任务管理器强杀，面板会停在最低亮度（状态文件保留原值）；按 Fn 亮度热键可立刻拉回，重新启动 exe 也会先自动恢复。正常唤醒、切全屏应用、退出和关机都会自动还原。
- 纯黑窗口会遮住远程桌面的画面（远程操作仍可唤醒并看到桌面）；如果远程软件配置了独立虚拟显示器，则不影响远程端。
- 它是"盖黑布"，不是切断显示器电源/背光，所以面板背光仍然亮着（LCD 几乎不发热也不老化像素；OLED 仍建议用显示器自己的关屏）。
- 多屏时覆盖整个虚拟桌面；只要前台是占满任意一块显示器的全屏窗口，就不遮盖。
- 单实例互斥用的是会话全局命名互斥体 `Global\DshBlackoutOverlay`。

## License

MIT
