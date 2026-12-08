# deskmesh 接入指南

本文面向两个调用方：

- 远程协助 `remoteassist`：被控端键鼠注入、双向剪贴板、屏幕布局、`Ctrl+Q` 全局热键；
- 跨端协同 `dde-cooperation`：屏幕边缘/全局输入捕获、对端注入、剪贴板、布局、热键。

公共 API 语义见 [api.md](api.md)，平台实现与权限见 [platforms.md](platforms.md)。
本库**不包含 barrier 代码、不实现跨端传输协议、不做屏幕采集**。Windows 与
macOS 后端与 Linux 共用同一套公共 ABI。

## 1. 快速开始

```cmake
find_package(deskmesh 0.1 REQUIRED)
target_link_libraries(app PRIVATE deskmesh::deskmesh)

# 需要 Qt 键/按钮映射时
target_link_libraries(app PRIVATE deskmesh::qt)
```

```cpp
#include "deskmesh/factory.h"
#include "deskmesh/log.h"

deskmesh::setLogCallback([](auto level, const std::string &message) {
    qInfo() << "[deskmesh]" << QString::fromStdString(message);
});

auto backend = deskmesh::createBackend();
const auto caps = backend->capabilities();
auto injector = backend->createInputInjector();   // caps.inputInject 时非空
auto clipboard = backend->createClipboard();      // 需要先 start()
auto layout = backend->createScreenLayout();
auto hotkeys = backend->createGlobalHotkey();
```

`createBackend()` 永不返回空指针；不可用时返回 null 后端（能力全 false）。实际选择的后端与原因
可通过 `backendName()` / `backendSelectionReason()` 查看。测试或强制后端时可设置
`DESKMESH_BACKEND=x11|wayland|windows|macos|null`（平台无关的值会被忽略并记录警告）。

## 2. remoteassist 接入

### 2.1 逐项映射

| remoteassist 现有实现 | 替换为 | 备注 |
|---|---|---|
| `businessService/devicecontroller.cpp` + `Robot`（XTest 键鼠注入） | `IInputInjector` | 事件模型从 Qt 事件改为 `InputEvent`/直接调用 |
| `DeviceController::initKeyboards()`（`Qt::Key -> Robot::Key` 大表） | `keysymFromQt()` | 映射规则已对齐：Shift 字符落到基准键 |
| `DeviceController::initMouseButton()` | `x11ButtonFromQt()` | 左 1、中 2、右 3 |
| `hotkey/qhotkey_x11.cpp`（`QHotkey`，`Ctrl+Q`） | `IGlobalHotkey` | `HOTKEY_INT = Qt::CTRL + Qt::Key_Q` → `{XK_q, ControlMask}` |
| `businessService/clipboard.cpp`（Qt `QClipboard` + 自定义消息） | `IClipboard` | 本地 selection 读写交给库；协议/文件传输仍由应用负责 |
| `QDesktopWidget`/`QScreen`/`devicePixelRatio` 坐标换算 | `IScreenLayout` | 多屏、负坐标、旋转、主屏 |
| `desktopcollect/desktopvideocapturer.cpp` 的屏幕选择/坐标 | `IScreenLayout` | 采集实现仍在 WebRTC/GStreamer 侧 |
| `XDG_SESSION_TYPE=wayland` 时的 `ClipboardLoader1` D-Bus 分支 | 暂保持不变 | P0 库的剪贴板只支持 X11，见 §2.7 |

### 2.2 鼠标

旧代码把远端上报的归一化坐标换算成“主屏几何 × devicePixelRatio + 偏移”：

```cpp
pointX = m_desktopRect.width() * screenPoint[0] * m_devicePixelRatioF + tempRect.left();
```

替换为按**目标屏幕**解释归一化坐标：

```cpp
// remoteScreenIndex 是远端报文中的屏幕序号；normX/normY 是 0..1 归一化坐标。
const auto screens = layout->screens();
if (remoteScreenIndex < 0 || remoteScreenIndex >= int(screens.size()))
    return;
const ScreenInfo &screen = screens[remoteScreenIndex];

const int x = screen.x + int(normX * screen.width);
const int y = screen.y + int(normY * screen.height);

switch (event) {
case QEvent::MouseMove:
    injector->movePointer(x, y);
    break;
case QEvent::MouseButtonPress:
    injector->movePointer(x, y);
    injector->button(x11ButtonFromQt(button), true);
    break;
case QEvent::MouseButtonRelease:
    injector->movePointer(x, y);
    injector->button(x11ButtonFromQt(button), false);
    break;
case QEvent::MouseButtonDblClick:
    injector->movePointer(x, y);
    injector->button(x11ButtonFromQt(button), true);
    injector->button(x11ButtonFromQt(button), false);
    injector->button(x11ButtonFromQt(button), true);
    injector->button(x11ButtonFromQt(button), false);
    break;
case QEvent::Wheel: {
    // Qt angleDelta 以 1/8 度为单位，120 = 一格；本库 wheel() 的单位是“格”。
    const QPoint angle = wheelEvent->angleDelta();
    injector->wheel(angle.x() / 120, angle.y() / 120);
    break;
}
}
injector->flush();
```

要点：

- X11 上 `ScreenInfo.scale` 来自 `Xft.dpi/96`，不是逐屏缩放；**不要再乘 `devicePixelRatio`**。
  如果远端发送的是设备像素而非归一化坐标，先除以 `ScreenInfo.scale` 再映射。
- 坐标允许为负（左侧/上方显示器）；不要 clamp 到 0。
- `QEvent::MouseButtonDblClick` 在 X11 上由服务器根据时间/距离判定；连续两次 press/release 即可。
- 批量注入后调用一次 `flush()`，不要每个事件都 `XSync`。

### 2.3 键盘

```cpp
#include "deskmesh/qt.h"

const uint32_t keysym = deskmesh::keysymFromQt(static_cast<int>(key));
if (keysym == 0) {
    // 无映射（例如某些 Qt 扩展键）；记录并忽略
    return;
}
injector->key(keysym, pressed);
injector->flush();
```

- `keysymFromQt()` 把字母映射为小写 keysym、把 `!@#$…` 映射到基准数字/标点键。
  远端必须在发送字符键前后发送 `Shift` 的按下/释放；这与现有 `DeviceController`
  `Key_Exclam -> Key1` 的行为一致。
- 现有 `m_bFunKeyPress`（Ctrl 按住时屏蔽 Q）和 `Key_Meta` 打开开始菜单属于**应用策略**，
  保留在 remoteassist 内，不要放进库。
- 非 Latin-1 字符会编码为 Unicode keysym；若被控端键映射没有对应键码，注入返回
  `NotSupported`，应用应提示“当前键盘布局不支持该字符”。

### 2.4 全局热键

```cpp
Hotkey quitHotkey{ XK_q, ControlMask };  // 现有 HOTKEY_INT
const Status status = hotkeys->registerHotkey(quitHotkey, [widget] {
    QMetaObject::invokeMethod(widget, "onHotkeyTriggered", Qt::QueuedConnection);
});
if (status.code == StatusCode::Conflict) {
    // 其它应用已占用 Ctrl+Q；提示用户或降级为窗口内快捷键
}
```

- 回调运行在库的热键线程，**不能直接操作 Qt 控件**；用 queued connection 投递到 GUI 线程。
- 注册成功后会同时抓取 CapsLock/NumLock 组合；一次物理按下只触发一次。
- 窗口隐藏/最小化时仍然有效，这符合远程协助“随时结束被控”的需求。
- 如果产品希望 `Ctrl+Q` 只在被控窗口激活时生效，请改用 Qt 窗口快捷键，而不是本库。

### 2.5 剪贴板

现有实现通过 `QClipboard::dataChanged` 读取本地内容并发送自定义消息，收到对端消息后用
`QClipboard::setMimeData()` 写回，并用 `disablePaste()` 规避回环。替换方式：

```cpp
// 1) 启动并注册“本地剪贴板被其它应用改写”的通知
clipboard->setCallback([&] {
    // 回调在库线程；不要在这里做网络阻塞，投递到应用队列
    QMetaObject::invokeMethod(this, [this] { syncLocalClipboardToPeer(); },
                              Qt::QueuedConnection);
});
clipboard->start();

// 2) 本地 -> 远端
void syncLocalClipboardToPeer() {
    const auto mimes = clipboard->mimeTypes();   // 例如 text/plain;charset=utf-8、image/png
    if (contains(mimes, "text/plain;charset=utf-8")) {
        const auto bytes = clipboard->read("text/plain;charset=utf-8");
        sendClipboardMessage("text/plain;charset=utf-8", bytes); // 应用自己的协议
    }
    // image/png / text/uri-list 同理
}

// 3) 远端 -> 本地：声明所有权并延迟提供数据
void applyRemoteClipboard(const std::string &mime, const std::vector<uint8_t> &data) {
    clipboard->write(mime, data);   // 不会触发上面的回调，无需 disablePaste
}
```

要点：

- `write()` 只声明 selection 所有权；对象必须保持存活才能响应其它应用的粘贴。
- 文本、PNG、文件列表（`text/uri-list`）都直接支持；>256 KiB 自动 INCR，应用无需分片。
- **回环抑制**：`write()` 不会触发回调；外部应用改写时回调恰好一次。原先
  `disablePaste()` 的临时清空手段可以删除。
- 文件复制协议仍由应用负责。远端发来的 URI 列表必须先经过
  `parseUriList()`（拒绝 `file:` 之外的 scheme、远端 host、`..` 穿越、NUL），
  再进入文件传输；不要直接把路径传给 `open()`/`QFile`。
- `read()` 返回空 `vector` 表示不可用或失败，失败原因看日志；空内容与失败无法区分。
- 如果 remoteassist 同时使用 Qt `QClipboard` 和本库，会互相抢 owner。**接入后只保留一个
  selection owner**，建议全部走本库。

### 2.6 屏幕布局

```cpp
const auto screens = layout->screens();
for (const auto &screen : screens) {
    // name/x/y/width/height/scale/rotation/primary
}
const ScreenInfo target = layout->screenAt(remoteX, remoteY); // 越界时返回最近屏幕

layout->setCallback([this] {
    QMetaObject::invokeMethod(this, [this] { refreshScreenCache(); },
                              Qt::QueuedConnection);
});
```

- 用于远端归一化坐标映射、被控端采集区域选择、多屏 DPI/旋转处理。
- `width/height` 是旋转后的尺寸；裁剪/编码时不要再交换。
- P0 的 X11 缩放在整个会话内是统一的 `Xft.dpi` 值；多屏不同缩放需要 XRandR transform，
  当前不解析。
- 布局回调在监听线程触发，需投递到 GUI 线程再更新缓存。
- 屏幕采集本身不在 P0 范围：继续使用现有 `DesktopVideoCapturer`/GStreamer；仅用
  `IScreenLayout` 替换其屏幕几何来源。

### 2.7 Wayland 注意事项

- P0 工厂在 Wayland 会话中会记录原因并**回退 X11**（XWayland）。此时：
  - `IInputInjector` 只能注入 XWayland 客户端，不能注入原生 Wayland 客户端；
  - `IClipboard` 操作的是 XWayland 的 CLIPBOARD，与 Wayland compositor 剪贴板不是同一个
    selection（部分桌面会桥接，但不可依赖）；
  - `IGlobalHotkey` 只在 XWayland 窗口聚焦时可靠。
- 因此 Wayland 会话下 remoteassist 应继续使用现有 Qt `QClipboard` /
  `ClipboardLoader1` 路径，直到 P2 的 libei + portal 剪贴板后端落地。
- 被控端注入在 Wayland 上需要 libei；P0 不提供，界面应禁用“远程控制”或提示切到 X11 会话。

## 3. dde-cooperation 接入 X11 后端

### 3.1 能力映射

| dde-cooperation 需求 | 本库能力 | 备注 |
|---|---|---|
| 屏幕边缘切换 | `IInputCapture` + `ScreenEdgeConfig` | experimental；一次进入边缘只报一次 |
| 对端键鼠注入 | `IInputInjector` | 与 barrier 的 XTest 注入二选一，不要同时启用 |
| 剪贴板同步 | `IClipboard` | 与 barrier 的 clipboardSharing 二选一 |
| 屏幕布局/links | `IScreenLayout` | 输出名可直接用于 barrier `section: screens` |
| 全局热键 | `IGlobalHotkey` | 注意与 barrier/桌面已有 grab 冲突 |

### 3.2 屏幕边缘

```cpp
ScreenEdgeConfig config;
config.left = true;        // 仅当本机位于对端左侧时启用
config.right = false;
config.thickness = 1;      // 1..2 px 即可
config.cornerSize = 0;     // 与 barrier switchCornerSize 对齐时填写

capture->setScreenEdge(config);
capture->setCallback([this](const InputEvent &event) {
    if (event.type != InputEvent::Type::ScreenEdge)
        return;
    // 不要在捕获线程做网络/UI 操作
    QMetaObject::invokeMethod(this, [this, event] { onScreenEdge(event); },
                              Qt::QueuedConnection);
});
const Status status = capture->start();
```

- 边缘按**虚拟桌面**边界判断：`x < thickness`、`x >= width - thickness` 等。
  多屏横向排列时“本机最左/最右”对应整个根窗口的左右边界，符合 KVM 场景。
- `ScreenEdge` 事件只带坐标，不带方向。应用根据 `x/y` 与配置判断方向：
  `x < thickness → 从左侧离开`，等等。
- 捕获包含**所有设备**的 raw 事件；barrier 自己注入的事件也会被捕获。若 barrier 仍在
  注入，需在应用层过滤“自己刚注入的事件”，或在切换到自研注入后关闭 barrier 注入。
- 在 Wayland 会话中 `start()` 不可用（后端能力 false/工厂回退 X11），不要启用边缘切换。

### 3.3 与 barrier 并存

- barrier 仍是独立进程：`/usr/libexec/dde-cooperation/barriers|barrierc`，由
  `ShareCooperationService` 用 `QProcess` 启动，参数/配置文件生成保持不变。
- **不要**同时启用 barrier 的剪贴板共享与本库 `IClipboard`：两个 selection owner 会互相抢占，
  并产生重复/回环同步。
- 边缘切换同理：barrier 自己处理屏幕边缘；如果启用本库捕获，应关闭 barrier 的边缘配置，
  避免一次穿越触发两次切换。
- 若继续使用 barrier 注入，就不需要 `IInputInjector`；只有在替换 barrier 输入通道时才启用。
- barrier 的 profile 使用 X11 输出名；可用 `IScreenLayout::screens()` 的 `name` 生成
  `section: screens` / `links`，避免硬编码。
- `xtestIsXineramaUnaware` 与多屏坐标：本库注入使用根坐标，XTest 默认按 Xinerama 处理；
  barrier 若仍使用旧 XTest 行为，注意两边坐标一致。

### 3.4 线程与生命周期

- 捕获/剪贴板/热键回调都不在 Qt GUI 线程，必须 queued 投递。
- 对象在应用退出时应先 `stop()` 再销毁；回调中不要销毁对象。
- 剪贴板需要保持存活才能响应粘贴；不要在一次同步后立即销毁。

### 3.5 Windows / macOS 接入差异

Windows/macOS 下代码路径与 X11 相同，只需注意：

- **权限**：macOS 的注入需要“辅助功能”，捕获需要“输入监视”。应在 UI 中检测
  `PermissionDenied` 并引导用户到系统设置；剪贴板、布局与热键不需要权限。
- **坐标**：Windows 使用进程 DPI 视图（`GetMonitorInfo`/`SendInput` 一致），macOS
  使用 Quartz points。跨端传输仍建议发送“屏幕序号 + 归一化坐标”，用
  `IScreenLayout::screens()` 换算，不要假设物理像素或全局 `devicePixelRatio`。
- **热键**：修饰位仍是 X11 mask；`Mod1Mask` 在 macOS 映射为 Option、`Mod4Mask`
  映射为 Command。纯 Unicode 字符键不能注册为热键（返回 `NotSupported`）。
- **剪贴板**：文本/URI 列表/PNG 已做平台映射；其它 MIME 通过自定义格式/类型
  原样传递。macOS 的 `text/uri-list` 仅支持本地 `file:` URL。
- **注入限制**：Windows 不能向更高完整性级别进程注入（UIPI）；macOS 安全输入
  （密码框）场景下捕获可能静默缺失。
- **生命周期**：回调线程与 X11 不同（Win32 钩子线程、macOS event tap 线程；macOS
  热键回调可能来自主线程），仍然禁止在回调中阻塞或销毁对象。

### 3.6 Wayland 现状

- barrier 2.4.0 只有 X11/Windows/macOS 输入后端，没有 Wayland；dde-cooperation 的
  Wayland 分支目前是空实现。
- P0 的本库在 Wayland 会话回退 X11，只覆盖 XWayland；原生 Wayland 的全局捕获/注入
  需要 P2（portal RemoteDesktop + libei）。在 P2 完成前，跨端协同在 Wayland 下应明确
  提示“不支持”或要求 X11 会话。

## 4. barrier 进程适配层的边界

**结论：barrier 不进入 `deskmesh`，也不被本库链接。**

| 允许放在适配层 | 禁止进入本库 |
|---|---|
| `QProcess` 启动/停止/重启 `barriers`/`barrierc` | `#include` barrier 头文件、链接 barrier 静态/动态库 |
| 生成/清理 profile 目录与配置文件 | 复制 barrier 源码、协议实现、密钥/加密代码 |
| 端口/地址/隧道参数、日志与退出码处理 | 把 barrier 的 GPL-2.0-only 代码编进 GPL 库 |
| 通过 stdin/stdout 发送关闭字符等进程控制 | 让本库依赖 barrier 的数据结构 |

- 许可证：barrier 2.4.0 为 **GPL-2.0-only**，dde-cooperation 为 GPL-3.0-or-later。
  独立进程 + 独立包是当前可行的聚合边界；仍需法务确认 GPL-2.0-only 与 GPL-3.0 的聚合/
  分发方式，并履行 GPL-2.0 源码提供义务。
- 安装路径保持 `usr/libexec/dde-cooperation/barriers|barrierc`（见
  `debian/dde-cooperation.install`），不要安装到 `/usr/bin`。
- 适配层建议单独命名为 `barrierprocess`（不放入本仓库），只暴露
  `start(config)`/`stop()`/`restart()`/`isRunning()`/`logLine()` 之类接口；
  上层通过隧道/端口与 barrier 通信，不共享内存或对象。
- 长期路线：用本库的捕获/注入/剪贴板 + 现有隧道替换 barrier 的跨端协议，才能去掉
  GPL-2.0-only 依赖；这属于 P3/P4，不在本期范围。

## 5. 验证清单

```sh
# 注入：Xvfb + xev
xvfb-run -a -s "-screen 0 1280x1024x24" sh -c '
  xev -geometry 400x300+0+0 > /tmp/xev.log & sleep 0.5
  DESKMESH_BACKEND=x11 injectdemo --move 100,100 --button 1 --text Hi
  sleep 0.3; grep -E "KeyPress|ButtonPress|MotionNotify" /tmp/xev.log'

# 剪贴板：与 xclip 双向
printf hello | xclip -selection clipboard -i
DESKMESH_BACKEND=x11 clipboardtool read text/plain

# 大对象 INCR
DESKMESH_BACKEND=x11 clipboardtool write text/plain big.txt --hold 5 &
xclip -selection clipboard -o | wc -c

# 布局
DESKMESH_BACKEND=x11 layoutdump
xrandr --query

# 热键（含冲突）
DESKMESH_BACKEND=x11 hotkeydemo --selftest
DESKMESH_BACKEND=x11 hotkeydemo --conflict
```
