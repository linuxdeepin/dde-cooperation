# 平台实现说明

本文描述 Windows 与 macOS 后端的实现方式、线程模型、权限要求和已知限制。
公共 API 语义见 [api.md](api.md)。

> **P1 状态（2026-11）**：三端代码均已实现输入接管（`IInputGrabber`）、注入端状态
> （`IInputState`）和基准 keysym + `modifiers/lockState/isRepeat` 语义。
> Linux/X11 已在 `ctest` 中覆盖；Windows/macOS 已完成交叉编译/语法检查，但
> **尚未在真机上验证**（见 §5）。具体接口见 [api.md](api.md) §6.1/§6.2。
>
> P1 完成后的能力位：
>
> | 后端 | `inputGrab` | `inputState` | `clipboardPrimary` |
> |---|---|---|---|
> | X11 | true | true | true |
> | Windows | true | true | false |
> | macOS | true（需辅助功能权限） | true | false |
> | null / Wayland stub | false | false | false |
>
> X11 的 CLIPBOARD/PRIMARY 共用一个 I/O 线程和 owner window，但各自维护
> owner、MIME、INCR 和回调；`IClipboard` 的旧方法等价于 CLIPBOARD。

## 1. 后端与 ABI

公共 ABI 不随平台变化：

- 键值仍使用 **X11 keysym**（ASCII 直接使用码点，特殊键使用 `0xffxx`，
  Unicode 使用 `0x01000000 | codepoint`）。Windows 后端把它翻译为虚拟键
  (`VK_*`) 或 `KEYEVENTF_UNICODE`；macOS 后端翻译为虚拟键码 (`kVK_*`) 或
  `CGEventKeyboardSetUnicodeString`。
- 热键修饰位仍使用 X11 mask：`ShiftMask`/`ControlMask` 直接映射，`Mod1Mask`
  映射为 Alt/Option，`Mod4Mask` 映射为 Super/Windows/Command；
  `LockMask`/`Mod2Mask` 被忽略。
- 鼠标按键仍使用 X11 编号：1 左、2 中、3 右、8/9 后退/前进、4..7 滚轮。

Windows 与 macOS 后端在各自平台上编入同一个 `libdeskmesh`（Windows 为
`deskmesh.dll`），由 `createBackend()` 自动选择：

| 平台 | 默认后端 | 强制值 | 备注 |
|---|---|---|---|
| Windows | `windows` | `windows`、`win32`、`null` | 非交互窗口站（服务）自动回退 null |
| macOS | `macos` | `macos`、`cocoa`、`darwin`、`null` | 无权限时对象仍可创建，操作返回 `PermissionDenied` |

## 2. Windows

### 2.1 输入注入

- `movePointer`：`SendInput` + `MOUSEEVENTF_ABSOLUTE |
  MOUSEEVENTF_VIRTUALDESK`，按虚拟桌面归一化到 0..65535。
- `button`：左/中/右/XBUTTON1/XBUTTON2；4..7 映射为垂直/水平滚轮。
- `wheel`：一格 = `WHEEL_DELTA` (120)。
- `key`：优先映射到虚拟键（含扩展键标志）；无虚拟键的字符（é、中文、
  emoji）使用 `KEYEVENTF_UNICODE`，非 BMP 码点拆成 UTF-16 代理对。
- 受 UIPI 限制，不能向更高完整性级别的进程注入；`SendInput` 返回 0 且
  `GetLastError()==ERROR_ACCESS_DENIED` 时返回 `PermissionDenied`。

### 2.2 输入捕获与接管

- 专用线程安装 `WH_KEYBOARD_LL` 和 `WH_MOUSE_LL`，运行消息循环；
  `stop()` 通过 `WM_QUIT` 结束线程。公开的 `grab()`/`ungrab()`/`warpPointer()`
  从其他线程调用时经命令队列派发到钩子线程；从捕获回调调用时原地执行。
- **基准 keysym**：字符键用 `ToUnicodeEx`，但键盘状态数组**全部清零**，
  因此 Shift/Ctrl/Alt/Caps 不会参与解释；特殊键走 `vkToKeysym()`。
  不再调用 `shiftedKeysym()`。`ToUnicodeEx` 留下的 dead-key 状态在产生
  一个字符后立即用空格刷新，避免污染后续按键。
- 每个 key 事件填充 `modifiers`（`GetAsyncKeyState`：Shift/Ctrl/Alt/右 Alt
  作为 AltGr/LWin/RWin 作为 Super；Windows 不产生 Meta）、`lockState`
  （`GetKeyState(VK_CAPITAL/VK_NUMLOCK/VK_SCROLL)`）和 `group`
  （前台线程 HKL 在 `GetKeyboardLayoutList()` 中的序号，取不到为 0）。
  `isRepeat` 由同一虚拟键+扫描码仍处于按下状态判定。KeyUp 复用 KeyDown
  缓存的 keysym。
- 鼠标：按下/抬起、滚轮（累积小于一格的高精度滚动）、移动增量；
  屏幕边缘检测基于虚拟桌面 `SM_*VIRTUALSCREEN`。grab 期间运动事件的
  `deltaX/deltaY` 来自 `MSLLHOOKSTRUCT.pt` 的相邻差值，`x/y` 只是本机参考。
- **接管**：grab 时低级钩子在处理完事件后返回 `1` 吞掉本地输入；未 grab
  时调用 `CallNextHookEx()`。`LLKHF_INJECTED`/`LLMHF_INJECTED` 事件始终
  放行且不参与状态快照，避免注入回环。
  - 光标：`ClipCursor` 限制在回中显示器，`SetCursorPos` 回中，
    `ShowCursor(FALSE)` 隐藏；回中产生的移动用预期坐标过滤。
  - 开始/结束 grab 时枚举物理按下的键和鼠标按钮，结束 grab 时用
    `SendInput` 释放，避免粘键。
  - 看门狗每 500 ms 检查输入桌面是否为 `Default`，并检测“光标远离回中点
    且超过 1 秒没有鼠标事件”；连续两次失败上报 `Lost`（安全桌面/会话切换/
    钩子失效）。
- 回调在钩子线程执行；低层钩子有超时限制，回调必须快速返回。

### 2.3 剪贴板

- `WindowsClipboard` 同时实现 `IClipboardSelection`；`Clipboard` 选择等价于
  原有方法，`Primary` 的 `mimeTypes()` 返回空、`read()` 返回空、
  `write()` 返回 `NotSupported`、`setCallback()` 被忽略。
- 消息线程创建 message-only 窗口并调用 `AddClipboardFormatListener`；
  `WM_CLIPBOARDUPDATE` 触发回调。自身 `write()` 造成的序列号变化被抑制。
- 读取/写入使用重试的 `OpenClipboard`（剪贴板被其它进程占用时最多等待约
  500 ms）。
- 格式映射：

| MIME | Windows 格式 |
|---|---|
| `text/plain` / `text/plain;charset=utf-8` | `CF_UNICODETEXT`（UTF-16）+ 同名注册格式（原始 UTF-8） |
| `image/png` | 注册格式 `PNG` |
| `image/bmp` | `CF_DIB` / `CF_DIBV5`（自动加/去 14 字节 BMP 文件头） |
| `text/uri-list` | `CF_HDROP`（UTF-16 路径列表） |
| 其它 MIME | 以 MIME 字符串注册的自定义剪贴板格式 |

### 2.4 屏幕布局

- `EnumDisplayMonitors` + `GetMonitorInfoW`；主屏标志、设备名、旋转角度
  （`EnumDisplaySettingsW`）和每显示器 DPI（动态加载 `Shcore.dll` 的
  `GetDpiForMonitor`，失败时 scale=1.0）。
- 坐标与 `SendInput` 使用同一进程 DPI 视图；`scale` 仅作参考。
- 布局监听线程使用隐藏的顶层窗口接收 `WM_DISPLAYCHANGE` /
  `WM_SETTINGCHANGE`，并用 2 秒轮询兜底 DPI/设置变化；事件做 150 ms 去抖。

### 2.5 全局热键

- 专用线程创建 message-only 窗口并运行 `GetMessage` 循环。
- `RegisterHotKey(..., MOD_NOREPEAT)`；`WM_HOTKEY` 在热键线程触发回调。
- 同一进程重复注册返回 `Conflict`；`ERROR_HOTKEY_ALREADY_REGISTERED`
  同样映射为 `Conflict`。
- macOS 的 Carbon/Cocoa 应用注意：Windows 侧不依赖任何 UI 线程。

## 3. macOS

### 3.1 权限

| 能力 | 所需权限 | 未授权时的行为 |
|---|---|---|
| 注入 | 系统设置 → 隐私与安全性 → 辅助功能 | 操作返回 `PermissionDenied` |
| 捕获（旁听） | 系统设置 → 隐私与安全性 → 输入监视 | `start()` 返回 `PermissionDenied` |
| 捕获 + 接管 | 系统设置 → 隐私与安全性 → 辅助功能（active tap） | 旁听可用；`grab()` 返回 `PermissionDenied` |
| 剪贴板 / 布局 / 热键 | 无 | 正常工作 |

权限检查使用 `CGPreflightPostEventAccess()` / `CGPreflightListenEventAccess()`
（macOS 10.15+），旧系统回退到 `AXIsProcessTrusted()` 或直接尝试创建 event tap。
`start()` 优先创建 active tap（`kCGEventTapOptionDefault`）；若失败但仍有
Input Monitoring 权限，则回退 listen-only，此时普通捕获可用、`grab()` 不可用。
权限授予后需要重新 `start()`（或重启进程），event tap 不会原地升级。

### 3.2 输入注入

- 指针：`CGEventCreateMouseEvent` + `CGEventPost(kCGHIDEventTap, ...)`；
  按下按钮时移动使用对应的 dragged 事件类型。
- 按钮：左/右/中/其它；X11 的 8/9 映射为 Quartz 的额外按钮 3/4。
- 滚轮：`CGEventCreateScrollWheelEvent`（line 单位）；4..7 与 Windows 一致。
- 键盘：`CGEventCreateKeyboardEvent` + 显示器虚拟键码；无键码的字符使用
  `CGEventKeyboardSetUnicodeString`。注入器维护 Shift/Control/Option/Command/
  CapsLock 的 flags，并设置到每个事件上，保证合成事件序列状态一致。
- 本地按键布局非美式时，字符键的物理键码可能不同；注入优先保证“字符正确”
  （Unicode 回退），特殊键/热键使用 ANSI 键码表。

### 3.3 输入捕获与接管

- 专用线程创建 `kCGSessionEventTap` event tap（有辅助功能权限时 active，
  否则 listen-only），运行 `CFRunLoop`；`stop()` 通过 `CFRunLoopStop` 结束。
  `grab()`/`ungrab()`/`warpPointer()` 从其他线程经 CFRunLoop source 命令队列
  派发；从捕获回调调用时原地执行。
- **基准 keysym**：字符键用 `UCKeyTranslate`，`modifierKeyState=0`，当前布局
  来自 `TISCopyCurrentKeyboardLayoutInputSource()` / `kTISPropertyUnicodeKeyLayoutData`，
  并使用 `kUCKeyTranslateNoDeadKeysMask` 避免 dead-key 状态泄漏；**不再使用
  事件自带的 Unicode 字符串**。特殊键走 `keycodeToKeysym()`。
  KeyUp 复用 KeyDown 缓存的 keysym。
- 每个事件填充 `modifiers`：Shift/Control/Command 来自事件 flags，Command
  映射为 Super；左右 Option 由 keycode 跟踪，左 Option 为 Alt、右 Option 为
  AltGr（macOS 不产生 Meta）。`lockState.capsLock` 来自 `AlphaShift`；
  Num/Scroll 恒为 false；`group` 为当前 TIS 输入源在启用输入源列表中的序号
  （取不到时使用输入源 ID 的稳定哈希）。
- `isRepeat` 直接取 `kCGKeyboardEventAutorepeat`。
- CapsLock 在 macOS 上只有翻转事件，因此每次翻转合成一对
  KeyPress+KeyRelease(`Caps_Lock`)，让接收端只翻转一次且不残留按下状态。
- 鼠标：移动/拖拽、按键、滚轮；触控板的高精度滚动按 16.16 定点累积成格。
  grab 期间运动事件的 `deltaX/deltaY` 直接取 `kCGMouseEventDeltaX/Y`。
- 屏幕边缘：所有活动显示器 bounds 的并集，缓存 1 秒；grab 期间不产生
  `ScreenEdge`，ungrab 后抑制边缘直到指针离开边缘带。
- **接管**：active tap 在 grab 时返回 `NULL` 吞掉事件；未 grab 时原样返回。
  通过 `kCGEventSourceUnixProcessID == getpid()` 或
  `kCGEventSourceUserData == "KVMSHKEY"` 过滤自身注入，注入事件永不吞掉。
  - `CGAssociateMouseAndMouseCursorPosition(false)` 断开物理鼠标与光标，
    `CGWarpMouseCursorPosition()` 回中，`CGDisplayHideCursor()` 在所有活动
    显示器上隐藏光标；回中/显式 warp 产生的事件用预期坐标过滤。
  - 开始/结束 grab 时用 `CGEventSourceKeyState`/`CGEventSourceButtonState`
    枚举物理按下的键和按钮，ungrab 时注入 key up/button up 并恢复光标关联、
    显示光标、移动到 return 点。
  - tap 被 `kCGEventTapDisabledByTimeout` 连续禁用两次，
    或被 `kCGEventTapDisabledByUserInput`（安全输入）禁用时，清理 grab 并
    上报 `Lost`；普通超时会自动重新启用 tap。
- 回调在 event tap 线程执行；回调必须快速返回，否则 tap 可能被系统禁用。

### 3.4 剪贴板

- `MacClipboard` 同时实现 `IClipboardSelection`；`Clipboard` 选择等价于原有
  方法，`Primary` 的 `mimeTypes()` 返回空、`read()` 返回空、`write()` 返回
  `NotSupported`、`setCallback()` 被忽略。
- `NSPasteboard generalPasteboard`；`start()` 启动轮询线程（约 300 ms）
  比较 `changeCount`，自身写入的 changeCount 被抑制。
- 类型映射：

| MIME | Pasteboard 类型 |
|---|---|
| `text/plain` / `text/plain;charset=utf-8` | `public.utf8-plain-text`（另写同名自定义类型） |
| `image/png` | `public.png` |
| `image/tiff` | `public.tiff` |
| `text/html` | `public.html` |
| `text/uri-list` | 文件 URL 对象 / `NSFilenamesPboardType` |
| 其它 MIME | 以 MIME 字符串作为自定义 pasteboard 类型 |

- 读取 `text/uri-list` 时只接受 `file:` URL（与 `parseUriList` 的安全规则
  一致）。

### 3.5 屏幕布局

- `CGGetActiveDisplayList` + `CGDisplayBounds`（Quartz 全局 point 坐标）、
  `CGDisplayRotation`、`CGDisplayIsMain`；`scale` 来自 backing store 与
  bounds 的比值（Retina 通常为 2.0）。
- 布局监听线程每 1 秒轮询并比较布局签名；不使用依赖主线程 run loop 的
  reconfiguration callback。

### 3.6 全局热键

- Carbon `RegisterEventHotKey` + `InstallEventHandler`，事件目标是
  `GetApplicationEventTarget()`；专用线程负责串行化注册/注销并通过自己的
  `CFRunLoop` 执行命令。**宿主应用必须运行主事件循环**（GUI 应用通常已经满足），
  否则 Carbon 热键事件不会被派发。
- 回调可能由 Carbon 在主线程派发，而不是库的专用线程；不要在回调中阻塞或销毁对象。
- `kEventHotKeyPressed`/`kEventHotKeyReleased` 用于保证一次物理按下只触发
  一次回调（抑制自动重复）。
- `eventHotKeyExistsErr` 映射为 `Conflict`。
- 只有能映射到 ANSI 虚拟键码的键可注册；纯 Unicode 字符键返回
  `NotSupported`。

## 4. 已知限制与与契约的差异

- 三端均**未实现屏幕采集**（`screenCast=false`）。
- Windows 输入注入受 UIPI 限制；受保护内容（UAC 安全桌面）不可注入。
  grab 期间按 Ctrl+Alt+Del / 切换会话/进入安全桌面会触发 `Lost`。
- **Meta**：Windows 和 macOS 都只有 Super 键（Windows 键 / Command），
  `ModifierMeta` 不会由捕获产生；`IInputState::setModifierState()` 收到
  `ModifierMeta` 时返回 `NotSupported`（全有或全无，不改变其它修饰键）。
- **AltGr**：Windows 用右 Alt、macOS 用右 Option 表示 `ModifierAltGr`；
  `ISO_Level3_Shift` 键码在 macOS 上映射到右 Option。左 Alt/Option 仍为
  `ModifierAlt`。布局若把右 Alt 用作普通 Alt，上报会偏 AltGr。
- **group**：Windows 是前台线程 HKL 在 `GetKeyboardLayoutList()` 中的序号；
  macOS 是 TIS 启用输入源列表序号（失败时为 ID 哈希）。二者只在
  发送端本机内有意义，接收端 `setLockState()` 不会改变键盘组。
- **dead key**：Windows 用清零状态 `ToUnicodeEx` 后立即空格刷新；
  macOS 使用 `kUCKeyTranslateNoDeadKeysMask`。两者都不把 dead key 的
  “组合结果”作为 keysym；某些布局中 level-0 本身是 dead key 的物理键
  可能得到 0 或字符键回退值，需真机矩阵确认。
- **CapsLock（macOS）**：flagsChanged 只有翻转，捕获侧合成 press/release 对；
  如果系统在 event tap 吞事件前已经改动了本地 Caps 状态，本地状态可能与
  远端不同步。
- **preserveFocus**：macOS 无可靠的“保持焦点”原语；grab 只吞事件、不改变
  焦点，因此该选项在 macOS 上是 no-op（效果等同 true）。Windows 低级钩子
  同样不改变焦点。
- **grab 权限（macOS）**：只有 active tap 能吞事件。若启动时只有 Input
  Monitoring 权限，则只能旁听；授权辅助功能后需要重新 `start()`。
- **注入回环**：捕获端过滤本进程注入和合成标记；但按契约，grab 期间
  **不吞掉**注入事件，因此单向注入场景下注入事件仍可能到达本地应用。
- Windows 低级钩子回调有系统超时；回调/命令耗时过长会导致钩子被移除或
  系统丢弃事件。macOS event tap 同理。
- macOS 布局监听为轮询实现（1 秒），布局变化通知有最多约 1 秒延迟。
- 多媒体键在 Windows 上映射到对应 `VK_*`；在 macOS 上仅音量键有键码，
  亮度等厂商键返回 `NotSupported`。
- 坐标语义：Windows 使用进程 DPI 视图，macOS 使用 Quartz points；跨端协议
  建议使用“屏幕序号 + 归一化坐标”，避免直接假设物理像素。
- macOS 额外鼠标按钮 >9 会以 X11 编号 10+ 上报，但现有注入器只支持
  1/2/3/8/9；协议层应过滤或扩展注入映射。

## 5. 验证状态

- Linux：`ctest` 覆盖 14 个测试（公共逻辑、Qt 适配器、X11 注入/剪贴板/布局/
  热键/捕获/grab/inputstate），2026-11-16 全部通过。其中 `test_x11_clipboard`
  的 15 个用例覆盖 CLIPBOARD/PRIMARY 独立 owner、xclip 双向互操作、
  2 MiB INCR 和按 selection 隔离的回调。
- Windows：MinGW-w64 交叉编译通过（库、`injectdemo`、`clipboardtool`、
  `layoutdump`、`hotkeydemo`、`capturetest`）；键位映射表由 Linux 上的
  `unit.keymaps` 覆盖。**真实注入/低级钩子/grab/剪贴板尚未在 Windows 真机验证**。
  建议用 `capturetest --selftest` 检查接口，再以
  `capturetest --grab --edges --seconds 60` 手工验证：
  - 基准 keysym：Shift+a 应打印 `keysym=0x61 mods=Shift`；CapsLock+a 应打印
    `keysym=0x61 locks=1xx`；AltGr+e 在德语布局应打印 `mods=AltGr`；
  - 钩子吞事件：grab 后本地记事本不应收到按键/鼠标；
  - 回中/隐藏光标/相对增量、ungrab 后按键释放与边缘抑制；
  - 150%/200% DPI、多屏、UAC 安全桌面、RDP、中文/美式/AltGr 布局。
- macOS：键位映射表由 `unit.keymaps` 覆盖；平台 API 代码在当前 Linux
  环境只能用桩头文件做 C++ 语法检查，**未用真实 SDK 编译、未在 macOS
  真机验证**。需要在 macOS + Xcode Command Line Tools 中编译，并手工验证：
  - Accessibility（active tap + grab + 注入）与 Input Monitoring（仅旁听）
    两种授权组合；授权后重启进程；
  - `capturetest --selftest`、`capturetest --grab --seconds 60`；
  - active tap 吞事件、光标断开关联/隐藏/恢复、CapsLock 翻转、Secure Input
    触发 `Lost`、Retina/多屏、输入源切换（group 变化）；
  - 日语/中文输入源、非 ANSI 布局、dead key 序列。
