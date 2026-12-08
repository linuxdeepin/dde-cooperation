# deskmesh API 说明

本文描述 `deskmesh` 0.1 的公共 API，覆盖 Linux（X11，Wayland 预留）、Windows
与 macOS。接口定义位于 `include/deskmesh/`，所有接口均为纯虚类，平台类型与 Qt
类型不出现在公共头文件中。平台实现细节见 [platforms.md](platforms.md)。

## 1. 设计约束

- C++17；核心库在 Linux 依赖 libX11/libXtst/libXfixes/libXrandr/libXi，在
  Windows 依赖 `user32`，在 macOS 依赖 Cocoa/Carbon/ApplicationServices；
  **不链接 Qt/DTK/systemd**。
- 所有可能失败的操作返回 `Status`，异常不跨越 ABI；回调中抛出的异常由库捕获并记录日志。
- Linux 共享库 SONAME 为 `libdeskmesh.so.0`，Windows 为 `deskmesh.dll`，
  macOS 为 `libdeskmesh.0.dylib`；`version.h` 提供 `DESKMESH_VERSION_*` 与
  `DESKMESH_ABI_VERSION`。公共接口使用 `DESKMESH_EXPORT` 标注（Windows 的
  dllexport/dllimport）。
- 具体实现类只存在于 `src/`，调用方只看到接口；新增虚函数属于 ABI 变更，需要提升 ABI 版本或采用扩展接口。
- **Xlib 宏冲突**：`<X11/Xlib.h>` 把 `Status`、`KeyPress`、`KeyRelease`、`ButtonPress`、
  `ButtonRelease` 定义为宏。`types.h` 会 `#undef` 这些宏以便声明公共类型。因此：
  - 同时使用 Xlib 与公共头时，建议先包含 Xlib，再包含 `deskmesh/*`；
  - 之后不能再使用 `KeyPress` 等 Xlib 事件宏，请使用数值事件类型或自行在包含公共头之前捕获常量；
  - 这不会影响使用 Qt 的普通应用（Qt 不暴露这些 Xlib 宏）。

## 2. 错误模型

```cpp
enum class StatusCode { Ok, NotSupported, PermissionDenied, InvalidArgument,
                        Conflict, Disconnected, Internal };
struct Status { StatusCode code; std::string message; explicit operator bool() const; };
```

| 代码 | 含义 |
|---|---|
| `Ok` | 成功 |
| `NotSupported` | 当前后端/键映射/MIME/扩展不支持 |
| `PermissionDenied` | 缺少 XTest、macOS 未授予辅助功能/输入监视权限、Windows UIPI 阻止等 |
| `InvalidArgument` | 调用方参数非法（0 键码、负厚度、空 MIME） |
| `Conflict` | 热键已被本进程或其它客户端占用 |
| `Disconnected` | 显示连接不可用、超时或已停止 |
| `Internal` | 分配、协议或其它非预期错误 |

## 3. 线程模型

| 对象 | 平台资源 | 公共方法 | 回调线程 |
|---|---|---|---|
| `IInputInjector` | X11 `Display*` / Windows `SendInput` / macOS `CGEventSource` | 任意线程，内部互斥串行化 | 无 |
| `IClipboard` | X11 专用 I/O 线程 / Win32 监听窗口线程 / NSPasteboard 轮询线程 | 任意线程；X11 经命令队列派发，最长约 8 s 有界等待 | 独立回调线程 |
| `IScreenLayout` | X11 查询+监听连接 / Win32 隐藏窗口 / CoreGraphics | 任意线程，查询无共享可变状态 | 布局监听线程 |
| `IGlobalHotkey` | X11 专用线程 / Win32 消息线程 / Carbon event target | 任意线程，经命令队列派发 | 热键线程（macOS 可能为主线程） |
| `IInputCapture` | X11 专用线程 / Win32 钩子线程 / macOS event tap 线程 | 任意线程；配置加锁 | 捕获线程 |

回调约束：

- 回调中**不要阻塞**，也不要销毁正在回调的对象（否则内部 join 自身）。
- 热键回调中调用 `registerHotkey`/`unregisterHotkey` 会返回 `Internal`（避免自死锁）；
  `unregisterAll()` 在热键线程内是安全的。
- 剪贴板回调运行在独立线程，不占用 X11 I/O 线程；可在回调中调用 `read()`，但会等待 I/O 线程完成。

## 4. 数据类型

### InputEvent

```cpp
struct InputEvent {
    enum class Type { KeyPress, KeyRelease, PointerMotion, ButtonPress,
                      ButtonRelease, Wheel, ScreenEdge };
    Type type;
    uint32_t keysym;     // 基准 keysym；Unicode 为 0x01000000 | codepoint
    int32_t x, y;        // 根坐标绝对位置（逻辑像素，可为负）
    int32_t button;      // 1=左 2=中 3=右，其余 X11 编号
    int32_t deltaX, deltaY;
    uint64_t timestampUs; // 服务器时间，折算为微秒
    uint32_t modifiers;   // ModifierFlag 位掩码
    LockState lockState;  // Caps/Num/Scroll + group
    bool isRepeat;        // 自动重复的 KeyPress
};
```

- **坐标**：虚拟桌面根坐标。多屏布局可能使用负坐标；`IScreenLayout::screenAt()` 可判断落在哪块屏。
  grab 期间 `PointerMotion` 的 `x/y` 只是本机参考，跨端必须使用相对增量 `deltaX/deltaY`。
- **滚轮**：单位为“格”（detent），不是 Qt 的 angle 单位。正值 `deltaY` 向上/远离用户，
  正值 `deltaX` 向右。Qt 的 `angleDelta()/120` 可直接作为格数使用。
- **keysym**：key event 上报**基准 keysym（level 0，不含 Shift/Caps 解释）**，
  修饰状态由 `modifiers`/`lockState` 独立携带。接收端先同步修饰/锁键状态，再注入基准键。
  非 Latin-1 字符使用 Unicode keysym；若目标键映射没有对应键码则返回 `NotSupported`。
- **modifiers**：`ModifierShift/Control/Alt/Meta/Super/AltGr`，与 X11 mask 无关。
- **lockState**：`capsLock/numLock/scrollLock` 与 `group`；X11 的 group 来自 XKB，
  Windows/macOS 填平台布局序号，无概念时填 0。
- **isRepeat**：服务器自动重复产生的 KeyPress；状态键重复也包括在内。

### ScreenInfo

```cpp
struct ScreenInfo {
    std::string name;   // XRandR 输出名 / Windows 设备名 / "display-<id>"
    int x, y, width, height; // 逻辑像素/point
    double scale;       // 参考缩放：Xft.dpi/96、DPI/96 或 backing-store 比例
    int rotation;       // 0/90/180/270
    bool primary;
};
```

X11/XRandR 没有逐输出缩放；P0 使用 `Xft.dpi`（缺省 96）换算为全局 scale，
再应用到每个输出。Wayland 后端（P2）将读取每个 `wl_output` 的 scale。
Windows 的坐标跟随进程 DPI 视图（与 `SendInput` 一致）；macOS 使用 Quartz
全局 point 坐标。跨端协议建议使用“屏幕序号 + 归一化坐标”。

### Hotkey / ScreenEdgeConfig

- `Hotkey::modifiers` 使用 X11 mask：`ShiftMask=1`、`ControlMask=4`、`Mod1Mask=8`（Alt）、
  `Mod4Mask=64`（Super/Meta）。`LockMask`/`Mod2Mask` 由实现内部处理。
- 屏幕边缘默认全部关闭；`thickness` 为触发带宽（像素），`cornerSize` 排除边两端区域。

## 5. IInputInjector

```cpp
virtual Status movePointer(int x, int y);
virtual Status button(int button, bool pressed);
virtual Status wheel(int deltaX, int deltaY);
virtual Status key(uint32_t keysym, bool pressed);
virtual Status flush();
```

- X11 实现使用 XTest（`XTestFakeMotionEvent`/`XTestFakeButtonEvent`/`XTestFakeKeyEvent`）；
  Windows 使用 `SendInput`；macOS 使用 `CGEventPost(kCGHIDEventTap, ...)`。
- 修饰键是普通按键：调用方负责成对发送 `Shift_L`/`Control_L`/`Alt_L` 与目标键。
- 滚轮映射为按钮 4（上）/5（下）/6（左）/7（右），每次一格产生一次按下+释放。
- 单次调用最多接受 100 格，超出会截断并记录警告。
- 方法本身不等待服务器；需要立即生效时调用 `flush()`（X11 内部 `XSync`，其它平台为空操作）。
- XTest 扩展缺失时，对象仍存在，但操作返回 `NotSupported`；显示不可用时返回 `Disconnected`。
- 无原生虚拟键的字符在 Windows/macOS 上直接注入 Unicode 码点；非 BMP 字符自动拆分为
  UTF-16 代理对。macOS 注入需要辅助功能权限。

## 6. IInputCapture（experimental）

```cpp
virtual Status start();
virtual void stop();
virtual void setCallback(std::function<void(const InputEvent &)>);
virtual Status setScreenEdge(const ScreenEdgeConfig &);
```

- X11 实现基于 XInput2 raw events（`XI_RawKeyPress/Release`、`XI_RawButtonPress/Release`、
  `XI_RawMotion`），通过 `XQueryPointer` 补充绝对坐标。Windows 使用
  `WH_KEYBOARD_LL`/`WH_MOUSE_LL`；macOS 使用 `CGEventTap`（P1 完成后由 listen-only
  改为 active tap）。
- X11 键事件用 `XkbKeycodeToKeysym(keycode, group, 0)` 取基准 keysym，并上报
  `modifiers`/`lockState`（含 XKB group）/`isRepeat`。Windows/macOS 的基准 keysym
  改造见 `docs/platforms.md` 的 P1 说明。
- 按钮 4–7 的按下被转换为一条 `Wheel` 事件，释放事件被吞掉。
- 屏幕边缘按虚拟桌面边界检测；进入边缘带时产生一次 `ScreenEdge`，离开后再次进入才会再次产生。
  在极端高频率运动下，raw motion 可能被服务器合并，边缘跳变可能丢失（实验性限制）。
- 合成事件同样会出现在捕获流中（XTest、`SendInput`、`CGEventPost`）；同一台机器上同时
  捕获与注入需要应用侧过滤。
- 回调在平台事件线程/钩子线程上执行，必须快速返回；Windows 低层钩子超时会导致事件被丢弃，
  macOS event tap 超时会被系统禁用（库会自动重新启用）。
- Wayland 后端（P2）能力为 false，工厂返回 `nullptr`；调用方应先检查
  `BackendCapabilities::inputCapture`。

### 6.1 IInputGrabber（可选接口）

```cpp
IInputGrabber *grabber = asInputGrabber(capture.get());
if (grabber) {
    GrabOptions options;
    options.hideCursor = true;
    Status status = grabber->grab(options);   // 接管本地键鼠
    ...
    status = grabber->ungrab(returnX, returnY);
}
```

- 由 `IInputCapture` 的同一对象实现，用 `dynamic_cast` 发现；没有该接口时返回 `nullptr`。
- `grab()` 会创建全屏 grab 窗口、抓取键盘/指针、隐藏光标并回中；成功后本机应用不再收到
  键鼠事件，事件改从 `IInputCapture::setCallback()` 输出。
- `ungrab(returnX, returnY)` 释放所有按下的键/按钮、恢复焦点、把光标移到返回点，并抑制一次
  边缘触发。调用方应把返回点放在边缘带内侧至少 `2*thickness+1` 像素处。
- grab 期间 `PointerMotion` 使用相对增量；`lockState()`/`pointerState()` 返回最后已知状态。
- `setGrabCallback()` 报告 `Grabbed/Ungrabbed/Lost/Failed`；`Lost` 表示平台撤销了 grab
  （焦点丢失、安全输入等），应用应停止转发并调用 `releaseAll`（接收端）。
- X11 已实现；Windows/macOS 在 P1 中实现。`BackendCapabilities::inputGrab` 表示可用性。

### 6.2 IInputState（可选接口）

```cpp
IInputState *state = asInputState(injector.get());
if (state) {
    state->setLockState(event.lockState);      // 幂等
    state->setModifierState(event.modifiers);  // 幂等
    injector->key(event.keysym, pressed);
}
```

- 由 `IInputInjector` 的同一对象实现，用 `dynamic_cast` 发现。
- `releaseAll()` 释放本 injector 注入过且仍按下的键/按钮；断线/切回本地时必须调用。
- `setModifierState()` 按规范位合成修饰键；缺少键码时返回 `NotSupported` 且不产生部分状态。
- `setLockState()` 同步 Caps/Num/Scroll；X11 不改变键盘组。Windows/macOS 只支持各自的锁键。
- `pointerState()` 查询本地指针位置和按钮。

## 7. IClipboard

```cpp
virtual Status start();
virtual void stop();
virtual std::vector<std::string> mimeTypes() const;
virtual std::vector<uint8_t> read(const std::string &mime);
virtual Status write(const std::string &mime, const std::vector<uint8_t> &data);
virtual void setCallback(std::function<void()>);
```

### 7.1 IClipboardSelection（可选接口）

```cpp
IClipboardSelection *selections = asClipboardSelection(clipboard.get());
if (selections)
    selections->write(ClipboardSelection::Primary, "text/plain", data);
```

- 由 `IClipboard` 的同一对象实现；现有 `IClipboard` 方法等价于 `ClipboardSelection::Clipboard`。
- X11 支持 `Primary`（PRIMARY selection），与 CLIPBOARD 独立 owner、INCR 和回调。
- Windows/macOS 没有 PRIMARY：`Primary` 返回 `NotSupported`，`mimeTypes(Primary)` 返回空，
  `BackendCapabilities::clipboardPrimary` 为 false。
- `start()`/`stop()` 仍在 `IClipboard` 上；两个 selection 共用一个 I/O 线程。

### 所有权与延迟提供

`write()` 执行的是“获取 CLIPBOARD selection 所有权并保存数据”，不是一次性拷贝。只要对象
存活且已 `start()`，其它客户端（xclip、Qt 应用、文件管理器）粘贴时会按需读取。对象停止或销毁
后，X 服务器会释放 selection。

### MIME 映射

| MIME | 提供的 X11 target | 说明 |
|---|---|---|
| `text/plain;charset=utf-8` | `UTF8_STRING`、`text/plain;charset=utf-8` | 首选文本格式 |
| `text/plain` | `UTF8_STRING`、`STRING`、`TEXT`、`text/plain` | 读取时优先 UTF8 |
| `image/png` | `image/png` | 二进制按 8 位格式传输 |
| `text/uri-list` | `text/uri-list` | 文件列表，CRLF 分隔 |
| `x-special/gnome-copied-files` | 同名 target | 兼容 GNOME/Deepin 文件复制（仅 X11） |
| 任意其它 MIME | 以 MIME 字符串 intern 的 atom | 原样提供 |

Windows 映射：文本为 `CF_UNICODETEXT`（另加同名 UTF-8 注册格式），`image/png`
为注册格式 `PNG`，`image/bmp` 为 `CF_DIB/CF_DIBV5`，`text/uri-list` 为
`CF_HDROP`。macOS 映射：文本为 `public.utf8-plain-text`，`image/png` 为
`public.png`，`image/tiff` 为 `public.tiff`，`text/html` 为 `public.html`，
`text/uri-list` 使用文件 URL；其它 MIME 作为自定义 pasteboard 类型。

`mimeTypes()` 读取当前 owner 的 `TARGETS` 并折算为 MIME；若自己持有 selection，则直接返回
已发布类型（文本会同时报告 `text/plain;charset=utf-8` 与 `text/plain`）。

### 大对象（INCR）

- 单次提供超过 256 KiB 或超过服务器最大请求时自动使用 INCR，块大小 64 KiB。
- 读取端自动重组 INCR，最大 64 MiB；超过上限或超时（5 s/块）返回空并记录日志。
- `MULTIPLE` 请求受 ICCCM 限制：某个 target 的数据过大时该项回填 `None`，不做 INCR 嵌套。

### 回环抑制

- 通过 `write()` 获得所有权不会触发 `setCallback()`。
- 其它客户端改变 owner 时回调**恰好一次**；回调在独立线程执行。
- 外部 owner 抢走 selection 后，本地缓存数据被清除，`read()` 返回新 owner 的内容。

### 读取语义

`read()` 是同步转换，最长等待约 8 s（命令队列 + 传输超时）。返回空 `vector` 表示该 MIME
不可用或传输失败，具体原因通过日志回调输出。空 payload 与失败无法从返回值区分，这是该
API 的已知限制。

### 安全

处理远端 `text/uri-list` 时请使用 `filelist.h` 的 `parseUriList()`：只接受 `file:` URI，
拒绝远端 host、NUL、`..` 路径穿越与非绝对路径；`makeUriList()` 对路径做百分号编码。

## 8. IScreenLayout

```cpp
virtual std::vector<ScreenInfo> screens() const;
virtual ScreenInfo screenAt(int x, int y) const;
virtual Status setCallback(std::function<void()>);
```

- `screens()` 通过 XRandR 枚举已连接且有 CRTC 的输出；Windows 使用
  `EnumDisplayMonitors`；macOS 使用 `CGGetActiveDisplayList`。
- `screenAt()` 返回包含该点的输出；点在所有输出之外时返回中心距离最近的输出；
  无输出时返回空 `ScreenInfo`（`name` 为空、尺寸为 0）。
- `setCallback()` 首次调用会启动独立 XRandR 监听连接；变化经 120 ms 合并后回调一次。
- 查询与监听使用不同 `Display*`，可以并发调用。

## 9. IGlobalHotkey

```cpp
virtual Status registerHotkey(const Hotkey &, std::function<void()>);
virtual Status unregisterHotkey(const Hotkey &);
virtual void unregisterAll();
```

- X11 使用 `XGrabKey` 抓取根窗口，同时抓取 `0`、`LockMask`、`Mod2Mask`、
  `LockMask|Mod2Mask` 四种组合；Windows 使用 `RegisterHotKey(..., MOD_NOREPEAT)`；
  macOS 使用 Carbon `RegisterEventHotKey` 并通过 pressed 集合抑制重复。
  三端均保证 CapsLock/NumLock 状态不影响触发。
- 重复注册（同一对象或另一个 X 连接）返回 `Conflict`。
- 通过 `XkbSetDetectableAutoRepeat` 与“最近释放时间”双重抑制自动重复，一次物理按下只触发一次。
- `unregisterHotkey()` 对未注册的组合返回 `Ok`（幂等）。
- Windows 上 `RegisterHotKey` 的 `ERROR_HOTKEY_ALREADY_REGISTERED` 与 macOS 的
  `eventHotKeyExistsErr` 都映射为 `Conflict`。
- 键盘映射变化（`MappingNotify`）时刷新映射并记录警告；已注册组合不会自动重新解析 keysym。

## 10. 后端与工厂

```cpp
std::unique_ptr<IBackend> createBackend();
std::string backendName();
std::string backendSelectionReason();
```

选择顺序：

Linux：

1. `DESKMESH_BACKEND=x11|wayland|null` 强制指定（测试/嵌入 XWayland 时使用）；
2. `XDG_SESSION_TYPE=wayland` 或 `WAYLAND_DISPLAY` 非空时尝试 Wayland；
3. Wayland 后端不可用则回退 X11（`DISPLAY` 可连接）；
4. 都不可用则返回 null 后端，保证 `createBackend()` 永不返回 `nullptr`。

Windows：`DESKMESH_BACKEND=windows|win32|null`；默认 `windows`，不可见的服务
窗口站回退 null。macOS：`DESKMESH_BACKEND=macos|cocoa|darwin|null`；默认 `macos`。

选择原因会以 Info 级别写入日志，并保存在 `backendSelectionReason()` 中。P0 的 Wayland
后端是空实现，因此 Wayland 会话实际会回退到 X11；P2 接入 libei/portal 后再改变该行为。

| 能力 | x11 | wayland (P0 预留) | windows | macos | null |
|---|---|---|---|---|---|
| inputInject | ✔ | ✘ | ✔ | ✔ | ✘ |
| inputCapture | ✔（experimental） | ✘ | ✔ | ✔ | ✘ |
| clipboard | ✔ | ✘ | ✔ | ✔ | ✘ |
| screenLayout | ✔ | ✘ | ✔ | ✔ | ✘ |
| globalHotkey | ✔ | ✘ | ✔ | ✔ | ✘ |
| inputGrab | ✔（P1） | ✘ | ✔（P1） | ✔（P1） | ✘ |
| inputState | ✔（P1） | ✘ | ✔（P1） | ✔（P1） | ✘ |
| clipboardPrimary | ✔（M5） | ✘ | ✘ | ✘ | ✘ |
| screenCast | ✘（后续可扩展） | ✘ | ✘ | ✘ | ✘ |

`create*()` 在能力为 false 时返回 `nullptr`；调用方应同时检查能力位。

## 11. 日志

```cpp
using LogCallback = std::function<void(LogLevel, const std::string &)>;
void setLogCallback(LogCallback);
void logMessage(LogLevel, const std::string &);
```

默认输出到 stderr。回调可能来自任意内部线程，不能阻塞。没有 Qt/DTK/systemd 依赖。

## 12. Qt 适配器

`qt.h` 声明纯 `int`/`uint32_t` 接口：

```cpp
uint32_t keysymFromQt(int qtKey);
int qtKeyFromKeysym(uint32_t keysym);
uint32_t x11ModifiersFromQt(int qtModifiers);
int qtModifiersFromX11(uint32_t x11Masks);
int x11ButtonFromQt(int qtButton);
int qtButtonFromX11(int x11Button);
```

- 只有检测到 Qt6 Core 时才构建 `libdeskmesh-qt.a`；它只使用 Qt 头文件中的枚举值，
  **没有 Qt 符号/链接依赖**，因此不会把 Qt 引入核心库或运行时。编译时定义了
  `QT_NO_VERSION_TAGGING`，避免 Qt 的 `qt_version_tag` 版本标签符号；已用不链接 Qt 的
  下游程序验证该静态归档可直接链接。
- 字母映射为**未按 Shift 的小写 keysym**（`Qt::Key_A -> XK_a`）；调用方根据
  `Qt::ShiftModifier` 发送 Shift 按下/释放。
- 需要 Shift 的 ASCII 标点映射到基准键：`! -> XK_1`、`+ -> XK_equal`、`* -> XK_8`、
  `? -> XK_slash` 等，与 remoteassist 现有 `DeviceController` 的行为一致。
- 鼠标按钮：左 1、中 2、右 3、后退 8、前进 9。

## 13. 构建与链接

```cmake
find_package(deskmesh 0.1 REQUIRED)
target_link_libraries(app PRIVATE deskmesh::deskmesh)
```

Linux/macOS 也可以使用 pkg-config：

```sh
pkg-config --cflags --libs deskmesh
```

需要 Qt 适配器时链接 `deskmesh::qt`（或 `pkg-config --libs deskmesh-qt`）。
Windows 使用 CMake 包文件（`deskmeshConfig.cmake`）与 `deskmesh.dll` 的导入库。

## 14. 已知限制

- Wayland 为 P2 占位，portal 可用性探测尚未实现。
- X11 缩放为全局 `Xft.dpi` 推导，不是逐输出逻辑缩放。
- 输入捕获为 experimental：极端运动合并时可能漏掉边缘跳变；X11 已跟踪 XKB group。
- `MULTIPLE` 中的大对象不嵌套 INCR。
- X11 已支持 PRIMARY：与 CLIPBOARD 共用一个 I/O 线程和 owner window，但
  owner/MIME/INCR/回调各自独立；SECONDARY 不做。
- Windows/macOS 已实现 P1 接管/基准 keysym/状态同步；真机验证待做。
- X11 的 `MULTIPLE` 请求不嵌套 INCR（与 M5 前行为一致）。
- 三端均不实现屏幕采集。
- macOS 注入/捕获需要 TCC 权限；安全输入场景可能收不到事件。
- Windows 注入受 UIPI 限制。
- Xlib 宏冲突需要调用方注意包含顺序（见 §1）。
