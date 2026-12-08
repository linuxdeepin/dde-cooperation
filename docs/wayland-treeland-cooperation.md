# Treeland（Wayland）协同输入适配设计

- 日期：2026-12-04
- 状态：W0–W4 完成；DDM 单合成器登录路径已通过 `/usr` 前缀 deb 安装验证
  （greeter/桌面/协同抓取/按键重复/IME）
- 关联：`docs/barrier-replacement.md`、`docs/barrier-replacement-acceptance.md`、
  `.relay/PLAN.md`

## 1. 结论

Linux 上 barrier 替换的**协议与会话层已经跑通**：`coop-barrier` 实现 Protocol 1.6，
`ShareCooperationService` 进程内运行 ServerSession/ClientSession，deskmesh 的 X11 后端
提供输入注入、输入捕获/抢占、剪贴板、屏幕布局；`barrier_tests` 89 项、全量 CTest
串行 17/17 通过，`dpkg-buildpackage` 打包通过。真实双机互操作（T12）仍待第二台机器。

**treeland 已完成原生适配**（不再依赖 XWayland）：deskmesh 的 Wayland 后端实现
原生输入注入/捕获、剪贴板与布局；treeland 侧新增协同输入协议。2026-12-04 在测试机
用 headless treeland 0.12.2 + Xvfb 完成了 barrier Protocol 1.6 的双向端到端验证
（treeland 作 server → X11 注入；X11 作 server → treeland 注入），详见 9.4。

## 2. 测试机实测（2026-12-04）

测试机 `uzero@10.8.15.62`（UOS V25），已安装 treeland 0.12.2 + 手机控制虚拟指针
补丁（`feature/phone-control-virtual-pointer` @ `cb0c0b4`）；协同输入补丁在
`~/work/repo/treeland` 工作树，waylib/treeland 已增量构建，`wayland-info` 可见
`treeland_cooperation_manager_v1`。自动化测试使用 headless treeland（独立
`XDG_RUNTIME_DIR`），不触碰 tty2 上的登录/锁屏会话。关键 globals：

| 能力 | 协议 | 用途 |
|---|---|---|
| 键盘注入 | `zwp_virtual_keyboard_manager_v1` v1 | 客户端注入 |
| 指针注入 | `zwlr_virtual_pointer_manager_v1` v2（fork 补丁） | 客户端绝对/相对移动、按键、滚轮 |
| 剪贴板 | `ext_data_control_manager_v1` v1、`zwlr_data_control_manager_v1` v2 | 后台剪贴板读写 |
| 屏幕布局 | `wl_output` v4、`zwlr_output_manager_v1`、`treeland_output_manager_v2` | 输出几何/缩放 |
| 全局热键 | `treeland_shortcut_manager_v3` | 预留（barrier 服务当前未使用） |
| 屏幕采集 | `zwlr_screencopy_manager_v1`、`ext_image_copy_capture_manager_v1` | 手机控制用，barrier 不需要 |

**缺少全局输入捕获/抢占协议。** treeland 现有协议中没有等价于 X11
XInput2 + XGrabPointer 的能力：

- `treeland_keyboard_state_notify` 只通知 Caps/Num 等锁定状态；
- `treeland_capture` 只做屏幕采集；
- `treeland_debug` 的 `getEvents` 是 root-only 调试通道，不能作为产品路径；
- Wayland 标准协议没有全局键盘/指针监听，也没有输入抑制。

barrier 的边缘切换必须同时具备：全局指针位置/边缘检测、grab 后抑制本地投递、
转发相对位移/按键/滚轮、隐藏并回绕光标、ungrab 后释放按下状态。**没有合成器配合
无法实现**，所以 treeland 适配 = 合成器协议补丁 + deskmesh Wayland 后端 + 服务集成。

## 3. 方案选择

| 方案 | 结论 |
|---|---|
| A. treeland 新增协同输入协议（本设计） | ✅ 采用。与手机控制虚拟指针补丁同源，权限/生命周期可控，客户端可用标准 Wayland 事件队列 |
| B. XWayland 回退 | ❌ 只能控制 XWayland 应用，原生应用无输入，剪贴板/布局不互通 |
| C. evdev 捕获 + 虚拟指针注入 | ❌ 无法抑制本地投递（会双输入），权限/加速/多设备语义与合成器不一致 |
| D. 合成器内实现 barrier 服务 | ❌ 协议/TLS/状态机与现有实现重复，dde-cooperation 无法复用 |

方案 A 的边界：

- 首版只支持**单主屏、scale=1**（测试机 1920x1080）；多屏/分数缩放后续扩展。
- 只新增输入捕获/抢占；注入复用现有虚拟键盘/指针，剪贴板复用 data-control，
  布局复用 `wl_output`，热键首版返回不支持（服务未使用）。
- 安全模型不变：barrier 侧仍只允许 TLS + SHA-256 指纹，fail-closed。

## 4. 协议设计

新增 `treeland_cooperation_unstable_v1`（XML 见
`src/infrastructure/deskmesh/protocols/treeland-cooperation-unstable-v1.xml`）。

### 4.1 对象

```text
treeland_cooperation_manager_v1
  └─ create_capture(seat_name) -> treeland_cooperation_capture_v1
```

- 一个 seat 同时只允许一个 capture 处于 grabbed；重复 grab 返回 `seat_busy`。
- 只有通过 `wp_security_context_v1` 声明 `app_id = "dde-cooperation"` 的客户端
  才能 `create_capture`；否则协议错误 `permission_denied`。
- 未 grab 时只发送 `edge`（指针进入配置的边缘带），**不发送按键/按钮**，
  降低被动监听面。

### 4.2 请求

| 请求 | 语义 |
|---|---|
| `set_edges(edges, thickness, corner_size)` | 配置边缘带；`edges` 位掩码 1=左 2=右 4=上 8=下；坐标使用布局逻辑像素 |
| `grab(hide_cursor, preserve_focus, center_x, center_y)` | 进入抢占：抑制本地投递、隐藏光标、可回绕到中心（-1 表示输出中心）；保存按下状态 |
| `ungrab(return_x, return_y)` | 退出抢占：恢复光标、回绕到返回点、向本地焦点补发 pre-grab 按键/按钮的 release |
| `warp_pointer(x, y)` | 移动本地光标（grab 时用于中心哨兵，不产生转发 delta） |
| `destroy` | 销毁对象；若处于 grabbed 则先执行 ungrab 清理 |

### 4.3 事件

| 事件 | 发送时机 | 字段 |
|---|---|---|
| `edge(edge, x, y, time)` | 未 grab，指针进入边缘带（每次进入一次） | 边方向、布局坐标 |
| `motion(time, x, y, dx, dy)` | grabbed | 当前光标坐标 + 相对位移（加速后，与桌面一致） |
| `button(time, button, state)` | grabbed | Linux evdev 按钮号（BTN_LEFT=0x110…） |
| `axis(time, axis, value, discrete)` | grabbed | `value` 以 120/格 为单位，`discrete` 为原始离散值 |
| `key(time, keycode, state, keysym)` | grabbed | evdev keycode、按下/释放、level-0 keysym |
| `modifiers(modifiers, locked, group)` | grabbed 且状态变化 | 语义修饰键位（Shift/Ctrl/Alt/Meta/Super/AltGr）+ 锁定键位（Caps/Num/Scroll）+ 组 |
| `grab_state(state)` | grab/ungrab/失去抢占 | 0=ungrabbed 1=grabbed 2=lost |

### 4.4 合成器侧语义

- **边缘检测**：未 grab 时在指针 motion 路径计算 band；进入时发 `edge`，
  离开 band 后重新允许触发；ungrab 后设置 suppress，直到指针离开返回点所在 band。
- **grab**：
  1. 记录当前光标位置、可见性、键盘焦点、已按下按键/按钮（含 pre-grab）；
  2. 若 `hide_cursor`，调用 `WCursor::setVisible(false)`；
  3. 回绕到 `(center_x, center_y)`（哨兵，不向客户端产生 motion）；
  4. 之后指针 motion 不改变本地光标、不投递本地客户端，只转发 delta；
     键盘/按钮/滚轮同样只转发；
  5. 发送 `grab_state(grabbed)`。
- **ungrab**：
  1. 清除 grabbed（恢复本地投递）；
  2. 恢复光标可见性；
  3. 对 pre-grab 按下且未释放的 key/button 向当前焦点补发 release；
  4. 回绕到 `(return_x, return_y)`，设置边缘 suppress；
  5. 发送 `grab_state(ungrabbed)`。
- **失去抢占**：会话锁屏、VT 切换、客户端销毁时执行 ungrab 清理并发
  `grab_state(lost)`（客户端已消失则只清理）。
- **线程模型**：所有 Wayland 调用在合成器主线程；dde-cooperation 侧由独立事件线程
  消费，再投递到 barrier 会话队列。

## 5. deskmesh Wayland 后端

新增 `src/infrastructure/deskmesh/src/wayland/` 实现：

| 文件 | 职责 |
|---|---|
| `waylandconnection.{h,cpp}` | 普通连接 + 特权连接（security context）、registry、globals、输出信息、事件线程 |
| `waylandinjector.{h,cpp}` | `IInputInjector`：虚拟键盘/指针；keysym→xkb keycode、Unicode spare keycode、按钮/滚轮映射 |
| `waylandcapture.{h,cpp}` | `IInputCapture` + `IInputGrabber`：协同协议客户端、边缘配置、grab/ungrab、事件转换（keysym/modifiers/lockState/timestamp） |
| `waylandclipboard.{h,cpp}` | `IClipboard`：data-control 读写、MIME、分块/异步传输、owner 窗口（data device） |
| `waylandscreenlayout.{h,cpp}` | `IScreenLayout`：`wl_output` + `xdg_output` 逻辑几何/缩放/主屏 |
| `waylandbackend.cpp` | 能力探测：普通连接探测 seat/虚拟键盘/虚拟指针/data-control/output；特权连接探测协同 manager；缺失时记录原因，globalHotkey 能力暂为 false |

构建：`find_package(PkgConfig)` 检测 `wayland-client`、`xkbcommon`、`wayland-scanner`；
生成 `treeland-cooperation`、`wlr-virtual-pointer`、`virtual-keyboard`、
`ext-data-control`、`xdg-output` 客户端代码；定义 `DESKMESH_HAVE_WAYLAND`。
`debian/control` 增加 `libwayland-dev`、`libwayland-bin`，确保发布包启用原生后端。
X11/Win32 构建路径不变。

## 6. treeland 侧补丁

- 合成器：[`docs/patches/treeland-cooperation-0.12.2-20261205.patch`](patches/treeland-cooperation-0.12.2-20261205.patch)
  （基于 `feature/phone-control-virtual-pointer` @ `cb0c0b4`，含抓取期间按键重复、
  keysym 修复和锁屏/VT 切换撤销 grab）。
- 协议：[`docs/patches/treeland-protocols-cooperation-0.9.1-20261205.patch`](patches/treeland-protocols-cooperation-0.9.1-20261205.patch)
  （新增 `dde/treeland-cooperation-unstable-v1.xml` 并加入 CMake 列表）。

- `treeland-protocols`：新增 `dde/treeland-cooperation-unstable-v1.xml`。
- waylib：新增 `WCooperationManagerV1`（private protocol 类）：
  - `create_capture` 校验 `WClient::appId() == "dde-cooperation"`；
  - 在 `WCursorPrivate::on_motion/on_motion_absolute/on_button/on_axis` 与
    `WSeatPrivate::on_keyboard_key` 增加 capture hook（grab 时消费并转发）；
  - 管理光标可见性/位置、pre-grab 按下集合、边缘 suppress、生命周期；
  - 会话锁定/VT 切换时撤销 grab（`grab_state(lost)`），锁屏期间拒绝新 grab。
- treeland：`SessionSeatManager::createInputMethodProtocols()` 创建 manager 并
  绑定到 session；析构清理。
- 打包：treeland/treeland-protocols 用 `dpkg-buildpackage` 构建并通过 `dpkg -i`
  安装（`/usr` 前缀）；DDM 登录路径已验证，锁屏点击右侧箭头免密进入桌面。

## 7. 集成与错误处理

- `deskmesh::createBackend()`：Wayland 会话优先 Wayland 后端；虚拟键盘/指针缺失时
  才回退 X11，并在 `backendSelectionReason()` 记录原因。回退只覆盖 XWayland，
  因此 Wayland 可用但缺少协同 manager 时，注入/剪贴板/布局仍走原生后端，只有
  输入捕获能力为 false；`ShareCooperationService` 会记录
  “input capture is unavailable; server edge switching is disabled” 并禁用服务端
  边缘切换，而不是静默丢输入。
- 服务层接口不变：`createClipboard/createScreenLayout/createInputInjector/
  createInputCapture`；ServerSession 通过 `asInputGrabber()` 取 grabber。
- X11 回归：`DESKMESH_BACKEND=x11` 强制路径与现有测试保持不变。

## 8. 安全

- 协同协议只对 security-context 声明 `app_id=dde-cooperation` 的客户端开放；
  未声明/其他 app 返回 `permission_denied`，不建立 capture。
- 未 grab 时不下发键盘/按钮事件，只下发边缘事件；grab 期间的事件只进入
  dde-cooperation 进程，由 barrier 会话按 TLS/指纹策略转发。
- barrier 侧仍只允许加密连接，无明文回退；指纹缺失/不匹配 fail-closed。
- 虚拟指针/键盘沿用手机控制的权限模型；treeland 发布前补 dconfig/security gate
  的安全评审项。

## 9. 测试与验收

### 9.1 自动化（headless treeland）

测试机私有 `XDG_RUNTIME_DIR`（0700）+ `dbus-run-session`，
`WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_LIBINPUT_NO_DEVICES=1`；
headless 下用 `TREELAND_COOPERATION_CAPTURE_VIRTUAL=1` 让测试虚拟设备进入 capture，
产品会话不设置该变量。已完成：

1. 协议探针：绑定 manager、创建 capture、set_edges、grab/ungrab、warp — 通过；
2. 输入 E2E：grab 期间虚拟键盘/指针事件只进入 capture，本地投递被抑制；
   motion/button/axis/key 字段与 deskmesh 语义一致 — 通过；
3. 边缘：注入到左边缘收到一次 `ScreenEdge(x=0,y=360)` — 通过；
4. 生命周期：grab/ungrab 重复执行、capture 停止/重启、客户端断开 — 通过；
5. 剪贴板：两个独立进程经 ext-data-control 双向读写文本 — 通过。

### 9.2 真实会话联调

- 拓扑：X11 开发机 ↔ treeland 测试机（tty2 真实会话）；如第二台 treeland 可用，
  补 treeland ↔ treeland。
- 用例：边缘进入/退出、键盘（字母/组合键/F1–F12/中文 IME）、指针（移动/左右中键/
  滚轮）、剪贴板双向（文本/PNG）、断线重连、30 min soak、100 次 start/stop。
- 证据：`scripts/acceptance/collect-evidence.sh`、`monitor-session.sh`，
  补 `docs/barrier-replacement.md` 第 8 节。

### 9.3 回归

- X11 全量 CTest 最终 17/17 通过；首轮出现的 `barrier_tests`
  `ClientSessionTest.SendsLocalClipboard` TLS 连接重置属既有 flaky（该用例单独
  重复运行多次多数通过），与本次改动无关；
- `barrier_tests` 其余 88 项通过；
- 完整工程 Debug 构建通过（含 Wayland 后端与协议生成）。
- 打包：`dpkg-buildpackage -b -uc -us` 在临时副本中通过；包内
  `dde-cooperation` 链接 `libwayland-client`/`libxkbcommon`，
  `debian/control` 已增加 `libwayland-dev`、`libwayland-bin` 构建依赖。

### 9.4 双向 barrier 端到端实测（2026-12-04）

测试程序：`tests/barrier/barrier_e2e.cpp`（测试机工作树临时目标，不进入单元测试
套件）。server 端用 `EdgeSwitchController` 真实 grab/ungrab 并驱动本地注入，
client 端用真实 `ClientSession` 注入；TLS 双向指纹校验。

| 方向 | 拓扑 | 结果 |
|---|---|---|
| treeland → X11 | treeland headless server（Wayland capture/grab）→ Xvfb :99 client（X11 injector） | 通过：X11 `xev` 收到 KeyPress b、ButtonPress（左键/滚轮）；X11 指针最终到 (649,60)，与转发 delta 一致 |
| X11 → treeland | Xvfb :99 server（X11 capture/grab）→ treeland headless client（虚拟键盘/指针注入） | 通过：treeland monitor capture 收到 motion(dx=299,-160; 9,-300)、ButtonPress/Release、KeyPress b、Wheel(dy=1) |

同时修正了两处平台细节：

- **滚轮尺度**：wlroots virtual pointer 把 axis 值直接写入
  `wlr_pointer_axis_event.delta`（`delta_discrete=0`），treeland capture 按
  `delta*120` 折算 120ths；注入端每格应发 1.0，而不是 wl_pointer 的 10.0。
- **X11 PointerRoot focus**：Xvfb 无窗口管理器时，grab 后指针回绕到全屏 grab
  window 会产生 `FocusOut(detail=NotifyPointer)`；原实现误判为 Lost 并立即 ungrab。
  现在忽略该 pointer-follow focus 变化，真正的焦点丢失仍按 Lost 处理。

### 9.5 treeland ↔ treeland 端到端实测（2026-12-05）

拓扑：测试机单机双 headless treeland 实例（各自独立 `XDG_RUNTIME_DIR`/
`WAYLAND_DISPLAY`，`TREELAND_COOPERATION_CAPTURE_VIRTUAL=1`），
`DESKMESH_BACKEND=wayland` 两侧均走原生 Wayland 后端；TLS 双向指纹校验。
会话窗口取 60 s（早期 18–24 s 窗口下最后一步会在会话退出后执行，属测试脚本
预算不足，不是产品问题）。

| 用例 | 结果 |
|---|---|
| 输入 A→B / B→A | 通过：monitor capture 收到 motion(dx=299,-160; 9,-300)、ButtonPress/Release、KeyPress/Release b、Wheel(dy=1)；指针终值 (649,60) |
| 剪贴板文本双向 | 通过：30 字节文本双向一致 |
| 剪贴板 PNG 双向 | 通过：源 4490 B → 对端 11898 B（DIB 重编码），**逐像素一致（含 alpha）** |

实测发现并修复的两处真实缺陷：

- **SIGPIPE 崩溃**：`uasio::socket::send/send_to` 未带 `MSG_NOSIGNAL`，对端断开后
  写 socket 会按默认动作杀死进程；deskmesh 剪贴板管道的 detached 写线程也未屏蔽
  SIGPIPE。修复：uasio 发送改用 `MSG_NOSIGNAL`（非 Linux 平台为 0）；
  剪贴板写线程内 `pthread_sigmask(SIG_BLOCK, SIGPIPE)`；三个 app main 增加
  `signal(SIGPIPE, SIG_IGN)`。
- **32bpp BI_RGB DIB alpha 丢失**：`bmpDibToPng` 对 BI_RGB 32bpp 硬编码
  alpha=255，PNG→DIB→PNG 往返后透明像素变不透明。修复：32bpp 时取第四字节；
  24bpp 仍为 255。新增 `ClipboardImageTest.PreservesAlphaFor32BitDib` 回归。

## 10. 实施顺序

| 阶段 | 内容 | 验证 |
|---|---|---|
| W0 | 协议 XML + treeland-protocols/waylib/treeland 补丁骨架 | ✅ headless 绑定 manager、create_capture |
| W1 | 合成器侧 grab/边缘/事件转发 + 生命周期 | ✅ 协议探针 + headless E2E |
| W2 | deskmesh Wayland 后端（injector/capture/clipboard/layout/backend） | ✅ headless E2E + 双向 barrier E2E |
| W3 | 服务集成/错误路径/X11 回归 | ✅ 全量构建 + CTest；错误日志已补 |
| W4 | 真实 treeland 会话联调（用户手动切换） | ✅ 手工 PAM 真实会话完成（边界/IME/重复/性能/soak）；DDM 单合成器路径已通过 deb 安装验证（见 `wayland-treeland-boundary-tests.md` 2.9） |
| W5 | treeland ↔ treeland 双向（输入 + 剪贴板文本/PNG） | ✅ 同机双 headless 实例，两侧原生 Wayland 后端；见 9.5 |

## 11. 风险与待确认

1. **合成器补丁权限**：需要在测试机安装 patched treeland/treeland-protocols；
   保留 rollback 包，真实会话切换由用户手动执行。
2. **安全评审**：协同协议可捕获全局输入，发布前必须加 app id/dconfig gate
   并做安全评审；PoC 先按 app id 白名单。
3. **多屏/缩放**：首版单主屏、scale=1；测试机 1920x1080，1440p 仅 headless 补测。
4. **IME/Unicode**：沿用手机控制的 spare-keycode 方案，中文/emoji 单独用例。
5. **Wayland 协议稳定性**：treeland 协议为 unstable，需与 treeland 0.12.2 源码
   同步维护；升级时先跑协议探针。
6. **双机拓扑**：当前测试机 tty2 是 treeland 0.12.2 真实会话；X11 开发机 ↔
   treeland 测试机可直接联调。treeland ↔ treeland 已用测试机单机双 headless
   实例补齐（见 9.5）；**真实跨机网络/TLS 延迟**仍需两台机器单独验证。
