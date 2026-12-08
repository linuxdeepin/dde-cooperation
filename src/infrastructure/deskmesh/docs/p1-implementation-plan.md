# P1 实施状态与剩余工作：三端输入接管、状态同步与协议接入

- 日期：2026-11-16
- 基线：主线 `fbda748`（`feat!: add Windows/macOS backends and rename inputshare to deskmesh`）
- 验证：Linux/Xvfb `ctest` 14/14 通过
- **实施状态（2026-11-16）**：M0（公共契约）、M1/M2（X11 grab、基准 keysym +
  `IInputState`）、M3/M4（Windows/macOS P1 代码）、M5（X11 PRIMARY）已完成。
  剩余：Windows/macOS 真机验证、M6（协议/dde-cooperation 接入）、M7（验收/文档）。
- 结论：三端代码均已具备输入接管、基准 keysym、注入端状态同步和双 selection
  剪贴板（PRIMARY 仅 X11）；Windows/macOS 尚未真机验证，跨端协议和
  `dde-cooperation` 接入尚未开始。

## 1. 主线已经完成什么

| 能力 | X11 | Windows | macOS |
|---|---|---|---|
| 键鼠注入 | XTest | `SendInput` | `CGEventPost` |
| 全局捕获 | XInput2 raw（旁听） | `WH_KEYBOARD_LL`/`WH_MOUSE_LL`（旁听） | `CGEventTap` listen-only（旁听） |
| 剪贴板 | CLIPBOARD + INCR | Win32 Clipboard / CF_HDROP | `NSPasteboard` |
| 屏幕布局 | XRandR | `EnumDisplayMonitors` | CoreGraphics displays |
| 全局热键 | XGrabKey | `RegisterHotKey` | Carbon `RegisterEventHotKey` |
| 屏幕边缘 | 有 | 有 | 有 |
| 屏幕采集 | 无 | 无 | 无 |
| 输入接管 | **无** | **无** | **无** |
| 基准 keysym/锁键状态 | **无** | **无** | **无** |
| `releaseAll`/状态同步 | **无** | **无** | **无** |
| PRIMARY | **无** | 不适用 | 不适用 |

另有：

- `deskmesh` 改名、`export.h`、`docs/platforms.md`、`unit.keysyms`/`unit.keymaps` 已落地。
- Windows 仅 MinGW-w64 交叉编译验证；macOS 尚未编译验证。
- `dde-cooperation` 仓库中没有任何 `deskmesh`/`inputshare` 引用，仍走 barrier。

## 2. 缺口（按阻塞程度排序）

### G1 输入接管：三端都没有

没有接管时，捕获只能旁听，本机应用仍会收到同样的键鼠事件，KVM 会“双输入”；
鼠标到达屏幕边缘后也无法继续产生虚拟位移。

| 平台 | 现状 | 需要补 |
|---|---|---|
| X11 | `x11capture.cpp` 只选 XI2 raw events | 全屏 override-redirect 窗口、`XGrabKeyboard/XGrabPointer`、空白光标、warp 哨兵、焦点/按键恢复 |
| Windows | `wincapture.cpp:269,278` 的钩子始终 `CallNextHookEx` | grab 时从低级钩子返回 1 吞掉事件；`ClipCursor`/`SetCursorPos` 回中；隐藏光标；释放时恢复 |
| macOS | `maccapture.cpp:249` 使用 `kCGEventTapOptionListenOnly` | 改为 active tap（`kCGEventTapOptionDefault`），回调返回 `NULL` 吞事件；`CGAssociateMouseAndMouseCursorPosition(false)` + `CGWarpMouseCursorPosition`；`CGDisplayHideCursor`；需要辅助功能权限 |

副作用：现有三端都没有“本端注入事件过滤”（Windows 的 `LLKHF_INJECTED`/
`LLMHF_INJECTED`、macOS 的事件源标识、X11 的 XTest 事件）。接管后如果不加过滤，
自己的注入会被自己捕获，形成回环。P1 必须一起补。

### G2 键值语义：三端都把 Shift/Caps “烘”进 keysym

| 平台 | 证据 | 后果 |
|---|---|---|
| X11 | `x11capture.cpp:280-290` 按 `shiftPressed`/`capsLock` 选择 level | CapsLock 下字母大小写错误；无法把修饰状态传给对端 |
| Windows | `wincapture.cpp:340-377` 用带 Shift/Caps/AltGr 的 `ToUnicodeEx`，并做 `shiftedKeysym()` | 上报的是“字符”而不是“物理键 + 修饰” |
| macOS | `maccapture.cpp:356-386` 优先用事件自带的 Unicode 字符串，并做 `shiftedKeysym()` | 同上；修饰键信息丢失 |

`InputEvent` 目前也没有 `modifiers`、`lockState`、`group`、`isRepeat`
（`types.h:93-112`）。接收端无法正确同步 CapsLock/NumLock、无法区分自动重复、
无法处理布局组。

### G3 注入端状态：没有 `releaseAll`/锁键同步

- Windows injector 无按键集合；macOS injector 只维护 `flags_` 和 `buttons_`
  （`macinjector.cpp:128,273`），没有按键集合。
- 断开、切换回本地、抓取丢失时会留下粘键/粘按钮。
- 没有 `setModifierState`/`setLockState`，无法在进入远端时对齐 CapsLock/NumLock，
  也无法在丢包后纠偏。

### G4 PRIMARY

X11 只处理 CLIPBOARD（`x11clipboard.cpp`），中键粘贴不会同步。Windows/macOS
没有 PRIMARY 概念，API 上应明确返回 `NotSupported`，不要假装支持。

### G5 跨端协议与传输：完全未开始

本库按设计不实现传输协议；`dde-cooperation` 里也没有 `deskmesh` 引用。要形成可用的
KVM，还缺：

- `Enter/EnterAck/Input/Leave/Heartbeat/Clipboard` 消息与版本协商；
- 屏幕布局/边缘方向/入口点与返回点；
- 断线检测与两端 `releaseAll`；
- 剪贴板 CLIPBOARD/PRIMARY 的 selection 标识与 MIME；
- 传输安全（加密、认证、重放防护）。

这是下一个独立工作流，工作量不小于三端后端本身。

### G6 真机验证与 CI

- Windows：只有交叉编译和键映射单测；低级钩子吞事件、`SendInput`、剪贴板、UIPI
  都需要真机交互式桌面验证。
- macOS：尚未编译；active tap、TCC 权限、Secure Input、光标隐藏/恢复都需要真机验证。
- 没有 Windows/macOS 的 CI 构建任务；没有三端联调的自动化用例。

### G7 消费方接入

`remoteassist` 和 `dde-cooperation` 仍在用旧路径（barrier/Qt/XTest）。库能力再完整，
不接进去就不会产生用户价值；barrier 也仍然无法删除。

## 3. P1 完成定义（Definition of Done）

1. 三端 `IInputCapture` 上报**基准 keysym** + `modifiers`/`lockState`/`group`/`isRepeat`。
2. 三端提供 `IInputGrabber`：接管、屏蔽本机、隐藏/回中光标、可返回、释放所有按键。
3. 三端提供 `IInputState`：`releaseAll`、`setModifierState`、`setLockState`、
   `pointerState`。
4. X11 增加 PRIMARY；Windows/macOS 明确 `NotSupported`。
5. 三端能力位如实上报；Linux 集成测试覆盖 grab/state/primary；Windows/macOS
   至少可编译并有手工验收清单。
6. 跨端协议在 `dde-cooperation` 落地，完成 Linux↔Windows、Linux↔macOS 端到端联调。
7. 更新 `docs/api.md`、`docs/platforms.md`、`docs/integration.md` 和 P1 验收报告。

## 4. 跨平台公共契约（先冻结，三端共同遵守）

### 4.1 InputEvent 扩展

```cpp
struct LockState {
    bool capsLock = false;
    bool numLock = false;
    bool scrollLock = false;
    uint32_t group = 0;   // 键盘布局组/输入源序号；无此概念的平台填 0
};

struct InputEvent {
    // ... 现有字段不变 ...
    uint32_t modifiers = 0;   // ModifierFlag 位掩码
    LockState lockState;
    bool isRepeat = false;
};
```

- `keysym`：key event 时是**基准 keysym（level 0，不含 Shift/Caps 解释）**；
  非键事件为 0。
- `PointerMotion`：
  - 未 grab：`x/y` 绝对坐标，`deltaX/deltaY` 为增量。
  - grab 中：`deltaX/deltaY` 是相对增量，接收端必须用增量维护远端虚拟光标；
    `x/y` 只是本机参考，不能当远端坐标。
- `timestampUs`：本机单调时间，跨机不可比较。
- 序列化：不要 `memcpy` 结构体；固定小端/固定宽度，`LockState` 编码为 32 位 flags
  （caps=bit0、num=bit1、scroll=bit2）+ 独立 `group` uint32。

### 4.2 修饰位

```cpp
enum ModifierFlag : uint32_t {
    ModifierShift   = 0x0001,
    ModifierControl = 0x0002,
    ModifierAlt     = 0x0004,   // macOS Option
    ModifierMeta    = 0x0008,
    ModifierSuper   = 0x0010,   // Windows 键 / macOS Command
    ModifierAltGr   = 0x0020,   // 右 Alt / ISO_Level3_Shift
};
```

三端映射：

| 规范位 | X11 | Windows | macOS |
|---|---|---|---|
| Shift | `ShiftMask` | `VK_SHIFT`/`GetAsyncKeyState` | `kCGEventFlagMaskShift` |
| Control | `ControlMask` | `VK_CONTROL` | `kCGEventFlagMaskControl` |
| Alt | `Mod1Mask` | `VK_MENU` | `kCGEventFlagMaskAlternate` |
| Super | `Mod4Mask` | `VK_LWIN`/`VK_RWIN` | `kCGEventFlagMaskCommand` |
| AltGr | `ISO_Level3_Shift` 的 modifier | 右 Alt（`VK_RMENU`） | 右 Option |
| Meta | `XK_Meta_L/R` | 暂不产生 | 暂不产生 |

### 4.3 基准 keysym 的平台实现

- X11：`XkbKeycodeToKeysym(dpy, keycode, state.group, 0)`；level 0 为 `NoSymbol` 时
  回退 level 1、2，仍无则丢弃并计数。
- Windows：`ToUnicodeEx` 使用**清零的键盘状态**（Shift/Ctrl/Alt/Caps 全部清空），
  取基准字符再转 keysym；特殊键走 `vkToKeysym()`，**不再调用 `shiftedKeysym()`**。
  AltGr 通过 `VK_RMENU` 的 modifier 位单独上报，不并入字符。
  - dead key 注意：`ToUnicodeEx` 会修改内核 dead-key 状态；需要专用线程/状态清理，
    或调用后立即用空状态再走一次。实现时必须验证“先按 dead key 再按字母”的序列。
- macOS：`UCKeyTranslate` 用 `modifierKeyState=0` 取基准字符；当前输入源用 TIS API；
  特殊键走 `keycodeToKeysym()`，**不再用事件自带的 Unicode 字符串作为 keysym**。
  - `kCGKeyboardEventAutorepeat` 直接给出 `isRepeat`。
- 这是**物理键语义**：发送端上报“基准键 + 修饰”，接收端按自己的布局解释；
  两端布局不同时不保证字符完全一致（与 barrier 一致）。字符一致需要额外的 Unicode
  文本通道，不在 P1。

### 4.4 接收端注入算法

```cpp
const bool isStateKey =
    isModifierKeysym(event.keysym) || isLockKeysym(event.keysym);

if (!isStateKey) {
    state->setLockState(event.lockState);
    state->setModifierState(event.modifiers);
}

if (event.type == KeyPress) {
    injector->key(event.keysym, true);
} else if (event.type == KeyRelease) {
    injector->key(event.keysym, false);
    if (!isStateKey) {
        state->setLockState(event.lockState);
        state->setModifierState(event.modifiers);
    }
} else {
    // Button/Wheel：先同步状态再注入
    state->setLockState(event.lockState);
    state->setModifierState(event.modifiers);
}
```

- **发送端必须转发所有状态键事件**（修饰键 + Caps/Num/Scroll 的按下/释放）。
  接收端因此跳过状态键的双重应用，避免 CapsLock 翻转两次、Shift 重复按下。
- `setModifierState`/`setLockState` 幂等，只用于纠偏和首次同步。
- 如果协议变体不转发状态键，接收端必须改为对每个事件都同步，并在能力协商中声明，
  两种模式不能混用。
- 断线/切回本地：接收端 `releaseAll()`；发送端 `ungrab` 时释放本地按键。

### 4.5 Grab 生命周期

```text
本地（控制端）                              远端（被控端）
边缘命中 / 退出快捷键
  ── Enter(edge, entryX, entryY) ──────────► 远端移动光标到入口
  ◄──────────────────────── EnterAck ──────
  capture->grab()
  ── InputEvent 流 ────────────────────────► setLockState/setModifierState/inject
  ── Heartbeat ────────────────────────────►
  ◄──────────────────────── Leave/Heartbeat ─
  capture->ungrab(returnX, returnY)
  ── Leave ────────────────────────────────► releaseAll()
```

- `grab()` 成功前不能发送输入；失败（`Conflict`/`PermissionDenied`）回滚 `Enter`。
- 本地进程崩溃时 X11 自动释放 grab；Windows/macOS 需要进程退出清理钩子/tap；
  远端靠心跳超时 `releaseAll()`。
- 全局热键在 grab 期间不会触发（X11 的 XGrabKey、Windows 的 RegisterHotKey 都会被
  主动捕获覆盖）。退出组合键由应用在捕获事件流里匹配，并从转发流中过滤。
- 切回本地后抑制一次边缘触发，避免回位点落在边缘带内立即二次切出。

### 4.6 剪贴板 selection

- selection：`Clipboard`/`Primary`；SECONDARY 不做。
- 每个 selection 独立 owner、MIME、INCR、回调。
- X11 实现两者；Windows/macOS 的 Primary 返回 `NotSupported`，能力位 false。
- 协议层不要把两个 selection 合并成一条流。

### 4.7 能力位

`BackendCapabilities` 追加：

```cpp
bool inputGrab = false;
bool inputState = false;
bool clipboardPrimary = false;
```

X11 三者 true；Windows/macOS `inputGrab`/`inputState` true（P1 完成后），
`clipboardPrimary` false；Wayland/null false。

## 5. 公共 API（不改既有虚表）

新增独立接口，由现有对象多继承实现，调用方 `dynamic_cast` 发现；RTTI 必须开启。

### 5.1 IInputGrabber

```cpp
enum class GrabState { Grabbed, Ungrabbed, Lost, Failed };

struct PointerState {
    int32_t x = 0;
    int32_t y = 0;
    uint32_t buttons = 0;   // bit0 => button 1
    bool grabbed = false;
};

struct GrabOptions {
    bool preserveFocus = false;
    bool hideCursor = true;
    int centerX = -1;       // -1 => 主屏/根窗口中心
    int centerY = -1;
};

class IInputGrabber {
public:
    virtual ~IInputGrabber() = default;
    virtual Status grab(const GrabOptions &options = GrabOptions()) = 0;
    virtual Status ungrab(int returnX, int returnY) = 0;
    virtual bool isGrabbed() const = 0;
    virtual Status warpPointer(int x, int y) = 0;
    virtual LockState lockState() const = 0;
    virtual PointerState pointerState() const = 0;
    virtual void setGrabCallback(std::function<void(GrabState, const Status &)>) = 0;
};
```

- 由 `IInputCapture` 的同一对象实现；`grab()` 需要 `start()`，未启动则隐式启动。
- 从捕获线程（例如 `ScreenEdge` 回调）调用 `grab()/ungrab()` 原地执行；
  其它线程经命令队列派发，避免自死锁。
- `lockState()/pointerState()` 返回最后已知快照，不阻塞。

### 5.2 IInputState

```cpp
class IInputState {
public:
    virtual ~IInputState() = default;
    virtual Status releaseAll() = 0;
    virtual Status setLockState(const LockState &state) = 0;
    virtual Status setModifierState(uint32_t modifiers) = 0;
    virtual PointerState pointerState() = 0;   // 查询会访问平台显示连接
};
```

- 由 `IInputInjector` 同一对象实现。
- `releaseAll()` 只释放本 injector 注入过且仍按下的键/按钮。
- `setModifierState()` 全有或全无：任一修饰键无法合成则返回 `NotSupported`，不产生部分状态。
- `setLockState()` 幂等；X11 只切 Caps/Num/Scroll，不改键盘组；Windows 用
  `GetKeyState`/`SendInput`；macOS 只有 CapsLock，Num/Scroll 返回 `NotSupported`。

### 5.3 IClipboardSelection

```cpp
enum class ClipboardSelection { Clipboard, Primary };

class IClipboardSelection {
public:
    virtual ~IClipboardSelection() = default;
    virtual std::vector<std::string> mimeTypes(ClipboardSelection) const = 0;
    virtual std::vector<uint8_t> read(ClipboardSelection, const std::string &mime) = 0;
    virtual Status write(ClipboardSelection, const std::string &mime,
                         const std::vector<uint8_t> &data) = 0;
    virtual void setCallback(ClipboardSelection, std::function<void()>) = 0;
};
```

- 由 `IClipboard` 同一对象实现；现有方法等价于 `Clipboard`。
- X11 共用一个 I/O 线程和 owner 窗口；Windows/macOS 的 Primary 返回 `NotSupported`。

### 5.4 发现辅助

```cpp
inline IInputGrabber *asInputGrabber(IInputCapture *c) noexcept;
inline IInputState *asInputState(IInputInjector *i) noexcept;
inline IClipboardSelection *asClipboardSelection(IClipboard *c) noexcept;
```

## 6. X11 实现（参考实现，先做）

### 6.1 线程与命令队列

- 捕获线程独占 `Display*`；`grab/ungrab/warpPointer` 外部调用经自管道/eventfd 命令队列，
  捕获线程内调用原地执行。
- `lockState()/pointerState()` 返回加锁缓存。

### 6.2 grab 窗口与顺序

1. 保存指针、焦点、`XGetKeyboardControl`、`XQueryKeymap`（grab 前已按下的键/按钮）。
2. 创建 `InputOnly`、`override_redirect=True`、全根窗口，空白光标，事件 mask 包含
   Key/Button/Motion/Enter/Leave/Focus/Structure/Keymap。
3. `XMapRaised` + `XSync`；按需 `XSetInputFocus`。
4. `XGrabKeyboard`（`owner_events=True`，Async/Async），`AlreadyGrabbed` 50 ms 退避，
   总超时 1 s。
5. `XGrabPointer`（`owner_events=False`，confine_to=grab 窗口，cursor=None）；
   失败先 ungrab keyboard 再重试整组。
6. `XkbSetDetectableAutoRepeat(True)`；取消 root 上的 XI2 raw 选择，切 core 事件。
7. 哨兵 warp 到 center；`XSync`；发布 `Grabbed`。

### 6.3 warp 哨兵

对齐 barrier `XWindowsScreen.cpp:1910` 与 `:1587`：

1. 向 grab 窗口 `XSendEvent` 一个 `send_event=True` 的 `MotionNotify`（before）；
2. `XWarpPointer`；
3. 再发 after；
4. `XSync`。

事件循环中：第一个 `send_event` 进入丢弃态，第二个退出并重置 `lastX/Y`；丢弃态只丢弃
`MotionNotify`，键/按钮照常处理；超过 10 个 motion 未见 after 则警告并强制退出。

### 6.4 grab 中的运动

- 用 core `MotionNotify`（服务器已加速），不用 raw valuator。
- `delta = x_root - lastX`；更新 `lastX/Y`。
- 偏离 center 超过 32 px 时，先算 delta、再哨兵回中、最后发事件；事件 `x/y` 用回中前
  坐标，`delta` 用本次增量。
- 按钮 4–7 转 `Wheel`，吞 release。

### 6.5 grab 中的键盘

- `XkbStateNotify` 维护 `XkbStateRec`；启动时 `XkbGetState` 初始化。
- `keysym = XkbKeycodeToKeysym(dpy, keycode, state.group, 0)`，回退规则见 §4.3。
- `modifiers` 从 `state.mods` 映射；对正在按下的修饰键自身做一次修正（press 包含、
  release 不包含）。
- `lockState` 用 `XK_Caps_Lock`/`XK_Num_Lock`/`XK_Scroll_Lock` 的 modifier mask；
  `group=state.group`。
- `isRepeat`：detectable auto-repeat + `pressedKeys` 集合判断；不支持时置 false。
- 维护 `pressedKeys`/`pressedButtons` 供 ungrab 释放。
- `MappingNotify`/`XkbMapNotify` 刷新，不清空已按下集合。

### 6.6 ungrab / stop

1. 置 `grabbed=false`。
2. `XUngrabPointer`/`XUngrabKeyboard`。
3. 恢复焦点。
4. XTest 释放 `pressedKeys ∪ preGrabDownKeys` 和按钮；`XSync`；XTest 不可用则向
   当前 focus 发 KeyRelease 并告警。
5. 自动重复恢复为 False（Xlib 无法查询原值）。
6. 哨兵 warp 到 `returnX/returnY`（clamp）。
7. 销毁窗口/光标、恢复 raw 选择、`XSync`；切换前先丢弃残留 raw motion。
8. `lastEdge=NoEdge`，边缘带内抑制到指针离开带 + 2px（可加 300 ms）。
9. 发布 `Ungrabbed`。

注意：第 4 步的 XTest release 可能作为被动事件再次出现；应用在 `ungrab` 前停止转发，
并在 `Ungrabbed` 后丢弃短暂宽限期事件。grab 期间 `lastEdge=NoEdge`。

### 6.7 注入端状态

- 维护 `pressedKeys`、`pressedButtons`、`trackedModifiers`。
- `releaseAll` 遍历集合释放。
- `setModifierState` 计算 `desired ^ tracked`，先释放后按下，缺键码则全无操作。
- `setLockState` 先 `XSync` + `XkbGetState`，只对 Caps/Num/Scroll 差异注入
  press+release；`group` 只记录，不调用 `XkbLockGroup`；幂等比较忽略 group。
- `pointerState` 用 `XQueryPointer`，`grabbed=false`。

### 6.8 PRIMARY

- 把单 selection 状态抽成 `SelectionContext`（selection atom、published、INCR、callback、
  externalOwner）。
- 一个 owner window 同时持有 CLIPBOARD/PRIMARY；`SelectionClear/Request` 按 atom 分派。
- INCR key 仍是 `(requestor, property)`，不同 selection 天然隔离。
- 回环抑制按 selection 独立；只为注册了 callback 的 selection 派发变更。

### 6.9 布局变化

- grab 期间监听 `RRScreenChangeNotify`，更新根尺寸、`XMoveResizeWindow`、重算 center。
- 非 grab 的 `checkEdges()` 继续用根尺寸；布局变化后重置 `lastEdge`。

## 7. Windows 实现

### 7.1 接管

- 低级钩子已安装；grab 时 `keyboardProc/mouseProc` 返回 `1` 吞事件，ungrab 恢复
  `CallNextHookEx`。
- 必须过滤 `LLKHF_INJECTED`/`LLMHF_INJECTED`：自己的注入不能被自己捕获；
  grab 时也不要吞掉自己的注入（注入端通常在对端，但单向注入场景要防回环）。
- 光标：`ClipCursor` 到虚拟桌面/主屏；`SetCursorPos` 回中；隐藏光标用
  `ShowCursor(FALSE)` 或全屏透明窗口 + 空光标（需真机验证多屏/DPI）。
- 回中产生的 `WM_MOUSEMOVE` 用 `warping` 标志/预期坐标过滤，不发远端。
- 恢复：`ClipCursor(nullptr)`、`ShowCursor(TRUE)`、清空回中状态。
- 焦点不需要改：低级钩子全局生效，吞事件即可屏蔽本机应用。

### 7.2 键值

- `computeKeysym` 改为清零状态 `ToUnicodeEx`，不再 `shiftedKeysym()`；特殊键
  `vkToKeysym`。
- `modifiers` 用 `GetAsyncKeyState` 读取 Shift/Ctrl/Alt/RMenu/LWin/RWin。
- `lockState`：`GetKeyState(VK_CAPITAL)/VK_NUMLOCK/VK_SCROLL`。
- `group`：`GetKeyboardLayout(foregroundThread)` 的 `LOWORD`/HKL 序号；拿不到填 0。
- `isRepeat`：同一 `vkCode+scanCode` 在未释放时再次 KeyDown；或与 `info.time` 结合。
- 键释放复用 `downKeysyms` 缓存（现有逻辑可保留）。

### 7.3 注入端状态

- 记录 `pressedKeys`（vk+extended）、`pressedButtons`、`trackedModifiers`。
- `releaseAll` 用 `SendInput` 发 KEYUP/MOUSEEVENTF_*UP。
- `setModifierState` 用 `SendInput` 按/放 VK_SHIFT/VK_CONTROL/VK_MENU/VK_LWIN 等；
  AltGr 用右 Alt；缺键则 `NotSupported`。
- `setLockState` 用 `SendInput` 切换 Caps/Num/Scroll；`group` 只记录。
- `pointerState` 用 `GetCursorPos` + `GetAsyncKeyState` 按钮状态。

### 7.4 权限/限制

- UIPI：不能向更高完整性级别进程注入；`SendInput` 返回 0 且
  `ERROR_ACCESS_DENIED` → `PermissionDenied`。
- UAC 安全桌面/锁屏不可注入；grab 时用户按 Ctrl+Alt+Del 会打断，需要 `Lost`。
- 低级钩子回调有超时限制，回调必须快速返回。

## 8. macOS 实现

### 8.1 接管

- `CGEventTapCreate` 从 `kCGEventTapOptionListenOnly` 改为 `kCGEventTapOptionDefault`；
  回调在 grab 时返回 `NULL` 吞事件。
- 权限：active tap + 注入需要“辅助功能（Accessibility）”；listen-only 需要
  “输入监视（Input Monitoring）”。用 `CGPreflightPostEventAccess()`/
  `CGPreflightListenEventAccess()` 检查，未授权返回 `PermissionDenied`。
- 光标：`CGDisplayHideCursor`/`CGDisplayShowCursor`；`CGAssociateMouseAndMouseCursorPosition(false)`
  断开物理鼠标与光标；`CGWarpMouseCursorPosition(center)` 回中；ungrab 恢复关联。
- 运动：grab 中直接用 `kCGMouseEventDeltaX/Y`，不需要每次 warp；回中只在 grab 开始/
  布局变化/需要时做。
- 过滤自己的注入：事件源/进程标识或注入期间的 `suppress` 标志，避免回环。
- `kCGEventTapDisabledByTimeout`/`ByUserInput` 自动重新启用；连续超时要上报 `Lost`。

### 8.2 键值

- `handleKey` 改为 `UCKeyTranslate` + `modifierKeyState=0` + 当前 TIS 输入源；
  特殊键 `keycodeToKeysym`；不再优先用 `CGEventKeyboardGetUnicodeString`。
- `flagsChanged` 已产生修饰键事件；补 `modifiers` 快照。
- `lockState`：`CGEventSourceKeyState(kCGEventSourceStateHIDSystemState, kVK_CapsLock)`；
  Num/Scroll 不适用（false）。
- `group`：TIS 输入源 ID 的稳定序号/哈希；拿不到填 0。
- `isRepeat`：`CGEventGetIntegerValueField(event, kCGKeyboardEventAutorepeat)`。

### 8.3 注入端状态

- 记录 `pressedKeycodes`、`pressedButtons`、`flags_`（现有 flags_/buttons_ 可复用）。
- `releaseAll` 用 `CGEventCreateKeyboardEvent` + `CGEventPost` 发 key up，按钮同理。
- `setModifierState` 用 modifier keycode 的 down/up 更新 `flags_`；保证后续事件 flags 一致。
- `setLockState` 只支持 CapsLock；Num/Scroll 返回 `NotSupported`。
- `pointerState` 用 `CGEventGetLocation(CGEventCreate(nullptr))` + 按钮状态。

### 8.4 限制

- Secure Input（密码框）下 event tap 可能收不到事件。
- 锁屏/登录窗口不可注入；grab 可能被打断，需要 `Lost`。
- 输入源切换、死键、非 ANSI 布局需要真机矩阵验证。

## 9. 测试与验收

### 9.1 Linux 自动化（先做）

新增：

- `test_x11_grab`：接管证明（测试窗口 0 事件）、光标回中、warp 哨兵、grab 冲突、
  ungrab 恢复焦点/按键、stop while grabbed、边缘抑制。
- `test_x11_inputstate`：releaseAll、setModifierState、setLockState 幂等、
  pointerState。
- `test_x11_clipboard_primary`：双向、2 MiB INCR、回调一次、与 CLIPBOARD 独立。
- `test_x11_capture` 扩展：基准 keysym（Shift+a → `XK_a` + Shift；CapsLock+a →
  `XK_a` + caps）、isRepeat、group。

### 9.2 Windows 自动化/手工

- 可编译性：MinGW-w64 交叉编译 + 单元键映射。
- 手工验收工具：`capturetest`（打印 keysym/modifiers/locks/group/repeat、grab/ungrab
  热键、光标/回中状态）。
- 真机矩阵：Win10/Win11、100%/150%/200% DPI、多屏、UIPI 高低权限、UAC 桌面、
  RDP 会话、中文/美式/AltGr 布局。
- 自动化：GitHub Actions `windows-latest` 编译 + 单测；钩子/注入的界面测试视 runner
  交互桌面能力决定，至少保留手工清单。

### 9.3 macOS 自动化/手工

- 可编译性：GitHub Actions `macos-latest` 编译 + 单测。
- 手工验收：Accessibility/Input Monitoring 授权、active tap 吞事件、光标隐藏/恢复、
  CapsLock、Secure Input、Retina/多屏、输入源切换。
- 自动化受 TCC 限制，至少保留脚本化 CLI 与手工矩阵。

### 9.4 端到端

- Linux↔Windows、Linux↔macOS 两台真机：
  - 边缘切出/切回，无双输入、无二次触发；
  - 远端光标按增量移动，手感与 barrier 对比；
  - CapsLock/NumLock 一致，无粘键；
  - CLIPBOARD/PRIMARY 双向（PRIMARY 仅 X11 端）；
  - 拔线/杀进程 1–2 s 内两端 releaseAll；
  - 退出快捷键在 grab 中生效且不透传。

## 10. 里程碑与建议顺序

| 里程碑 | 内容 | 估算 |
|---|---|---|
| M0 契约冻结 | `types.h`/`input.h`/`clipboard.h` 扩展、能力位、发现辅助；三端先编译通过（stub 返回 `NotSupported`） | 0.5–1 d |
| M1 X11 grab 参考实现 | grab 窗口、grab、哨兵、焦点/按键恢复、命令队列、`test_x11_grab` | 2–3 d |
| M2 X11 键语义 + 状态 | 基准 keysym、modifiers/locks/group/isRepeat、`IInputState`、`test_x11_inputstate` | 1.5–2 d |
| M3 Windows 接管 + 键语义 + 状态 | 钩子吞事件、ClipCursor/回中/隐藏光标、基准 keysym、releaseAll/setModifierState/setLockState、capturetest | 2–3 d |
| M4 macOS 接管 + 键语义 + 状态 | active tap、光标断开关联/回中、UCKeyTranslate、releaseAll/状态、真机权限验证 | 2–3 d |
| M5 PRIMARY | X11 SelectionContext 重构；Win/mac `NotSupported` | 1.5–2 d |
| M6 协议与 dde-cooperation 接入 | Enter/Leave/Input/Clipboard/Heartbeat、断线 releaseAll、边缘切换、双机联调 | 3–5 d+ |
| M7 验证与文档 | 三端 CI、真机矩阵、api/platforms/integration/P1 验收 | 2–3 d |

建议并行：

- M0 完成即可把 §4/§5 发给 Windows/macOS 实现方；
- M1/M2 与 M3/M4 可并行（不同平台、同一契约）；
- M6 依赖 M1 的 grab 语义和 M2 的事件字段，但消息层可以先写 mock 测试。

## 11. 风险

| 风险 | 影响 | 缓解 |
|---|---|---|
| X11/Mac/Windows 行为差异 | 同一契约三端不一致 | M0 先冻结字段/语义；每端用同一组测试向量 |
| Windows 低级钩子超时 | 系统静默移除钩子，接管失效 | 回调零阻塞；超时检测 + `Lost`；应用层 watchdog |
| Windows UIPI/UAC | 高权限窗口/安全桌面无法注入 | 明确 capability/错误码；产品提示 |
| macOS TCC/Secure Input | 无法捕获/注入 | 权限检查 + `PermissionDenied`；文档说明 |
| 死键/非美式布局 | 基准 keysym 计算错误 | `ToUnicodeEx`/`UCKeyTranslate` 专用测试序列；多布局矩阵 |
| 光标隐藏/恢复不配对 | 用户光标消失 | 引用计数/状态机；析构与异常路径都恢复 |
| ClipCursor/鼠标关联恢复失败 | 用户鼠标被限制 | 保存/恢复；崩溃由进程退出兜底；watchdog |
| 注入回环 | 自己捕获自己的注入 | 平台注入标志过滤（Windows/macOS）+ 应用层过滤 |
| 协议安全 | 明文输入/剪贴板泄露 | M6 单独做认证/加密/重放防护，不放进库 |
| 三端 CI 成本 | macOS/Windows 构建慢 | 分平台 job；Linux 集成测试为主，平台只做编译+单测 |

## 12. 立即要做的事（建议）

1. **提交本计划到主线**（当前 worktree 里是未跟踪文件），让 Windows/macOS 实现方
   按 §4/§5 对齐。
2. **做 M0**：先只改公共头和三个 backend 的 stub，不改行为，保证三端编译通过。
3. **做 M1/M2**：X11 先落地 grab + 基准 keysym + IInputState，作为参考实现和自动化测试。
4. **并行 M3/M4**：Windows/macOS 按同一契约实现；每端补 `capturetest` 手工工具。
5. **M6 另开工作流**：`dde-cooperation` 的协议/传输/边缘切换/剪贴板同步；这是决定
   barrier 能否删除的主线工作，不应塞进本库。
6. **M7 真机矩阵**：Windows/macOS 各一台，Linux 双屏；先跑通“边缘切出→输入→切回”
   最小闭环，再补锁键/剪贴板/断线。
