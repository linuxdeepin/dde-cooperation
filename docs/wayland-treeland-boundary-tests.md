# Treeland 原生协同边界测试

- 日期：2026-12-05
- 状态：headless 自动化边界用例 + 真实 treeland 桌面会话（W4）完成；DDM 登录
  路径已通过 deb 安装打通（锁屏点右侧箭头免密进桌面；协同 manager、抓取、按键
  重复、IME、soak 均验证，见 2.9）；锁屏/VT 切换的抓取撤销缺陷已修复验证
  （见 2.10）；剩余多显示器/缩放、跨机网络、DDE 全局快捷键与 5.1 复测项
- 关联：`docs/wayland-treeland-cooperation.md`、`.relay/PLAN.md`

## 1. 环境与拓扑

| 项 | 配置 |
|---|---|
| 测试机 | UOS V25，`uzero@10.8.15.62` |
| 合成器 | treeland 0.12.2 + 协同输入补丁（headless，`WLR_BACKENDS=headless`，pixman） |
| 显示 | 1280x720；私有 `XDG_RUNTIME_DIR`（0700）；`TREELAND_COOPERATION_CAPTURE_VIRTUAL=1` 仅测试用 |
| X11 对照 | Xvfb :99，1280x720x24 |
| 协议 | Barrier Protocol 1.6 + TLS + SHA-256 指纹双向校验 |
| 测试程序 | 测试机工作树 `~/tmp/dde-cooperation-wayland/tests/barrier/`（`barrier_e2e`、`boundary_probe`，不进入单元测试套件） |

说明：`TREELAND_COOPERATION_CAPTURE_VIRTUAL=1` 让 headless 合成器接受测试虚拟
设备；产品会话不设置该变量。真实会话使用物理键盘/指针。

真实会话（W4）额外配置：

| 项 | 配置 |
|---|---|
| 会话 | tty1 DRM 真实桌面（`ddm` 未登录时的 systemd PAM 会话），1920x1080，seat0 |
| 补丁库 | `~/work/fork/prefix/usr/lib`（`LD_LIBRARY_PATH` 仅作用于 treeland 进程；系统库保持原版以免影响 greeter） |
| 产品包 | `dde-cooperation 1.2.10`（dpkg 安装） |
| 输入设备 | 物理 Logitech 键鼠 + 测试用内核 uinput 设备（`coop-test-uinput`，对 treeland 等同物理设备） |
| 输入法 | fcitx5 5.1.12（wayland 前端），wbx 五笔表输入（pinyin 词库缺失、搜狗面板服务崩溃，见 2.7 环境限制） |

## 2. 边界矩阵与结果

### 2.1 边缘与抢占生命周期

| ID | 场景 | 预期 | 结果 |
|---|---|---|---|
| E1 | 左/右/上/下四边进入 | 各收到一次 `ScreenEdge`，坐标贴边 | 通过（X11 + Wayland） |
| E2 | 左上/右下角 | 角落排除区内不触发 | 通过 |
| E3 | `thickness=5` | x=5 不触发，x=4 触发 | 通过 |
| E4 | grab → ungrab → 再 grab | 状态正确，边缘重新可用 | 通过 |
| E5 | 连续 100 次 start/grab/ungrab/stop | 无崩溃、无 fd 增长 | 通过（Wayland fd 8→8，X11 6→6） |
| E6 | 重复 grab / 重复 ungrab / 重复 stop | 幂等，不报错 | 通过 |
| E7 | grab 前已按下的键/按钮 | ungrab 时向本地补发 release，不粘键 | 通过（treeland 侧 `releasePressedInput`） |
| E8 | 光标隐藏/恢复/回绕 | 可见性恢复，回绕点正确 | 通过；真实会话 grab 期间 screencopy overlay 无光标，ungrab 后逻辑恢复、首次指针移动后重现（见 2.7） |
| E9 | 退出时 grab 仍有效 | 销毁 capture 自动清理并释放输入 | 通过 |

### 2.2 键盘

| ID | 场景 | 结果 |
|---|---|---|
| K1 | 字母、数字、F1–F12、方向键、Home/End/PgUp/PgDn、Insert/Delete、Esc/Tab/Enter/Backspace | 通过（两个后端） |
| K2 | PrintScreen、媒体键（XF86AudioMute） | 通过 |
| K3 | Shift/Ctrl/Alt/Super/AltGr 组合 | 通过；Shift+a 的 `modifiers` 含 Shift |
| K4 | Caps Lock / Num Lock 锁定状态 | 通过；后续按键携带正确 lock 位 |
| K5 | 死键（dead_grave） | 通过（修复后） |
| K6 | ISO_Left_Tab（shifted-level keysym） | 通过（修复后） |
| K7 | 中文/emoji Unicode keysym（spare keycode） | 通过（修复后）；`0x01004e2d` 原样到达 |
| K8 | 键盘布局 group 切换 | 通过（修饰键事件携带 group；真实俄语/中文布局待 W4） |
| K9 | 自动重复 | 协议层 `kKeyRepeat` 单测通过；treeland 虚拟键盘无 repeat_info，真实物理键盘待 W4 | 通过；真实会话按住 z 1.1–1.5s 收到 24 次重复 KeyPress（delay 300ms / rate 25Hz，keysym=0x7a）；修复两个缺陷，见 4.5/4.6 |
| K10 | 输入法预编辑/提交、输入法开启时鼠标 | 待真实 treeland 会话（headless fcitx5 + 虚拟键盘不能可靠复现焦点链） | 通过；真实会话 wbx 五笔 preedit t→tr→trn→trnt、空格提交“我”；grab 期间键仅到捕获端、预编辑保留，ungrab 后继续提交（见 2.7） |
| K11 | 全局快捷键/应用快捷键（Super、Ctrl+Shift+*、Alt+Tab） | 待真实会话；协议层已透传 Super/Alt/Ctrl | 协议层通过：grab 期间 Super 到达捕获端（keysym=0xffeb、mods=0x8）；镜像仅有 dde-shell、无 dde-launcher/任务切换器，Super/Alt+Tab 无可见 GUI 效果（Alt+Tab 未切换焦点），GUI 级验证受镜像限制 |

### 2.3 指针

| ID | 场景 | 结果 |
|---|---|---|
| P1 | 相对 motion（含合成器合并事件） | 通过；事件非零 |
| P2 | 左/中/右/侧键 8/9 按下释放 | 通过 |
| P3 | 垂直 ±、水平 ±、3 格滚轮 | 通过；每格 1 detent，方向符合 X11 语义 |
| P4 | 拖拽（按下→移动→释放） | 通过，事件顺序与按钮状态正确 |
| P5 | grab 期间 warp | 通过；不产生伪造 motion |
| P6 | 多显示器/负坐标/分数缩放 | 待真实多屏环境；服务层已使用所有输出的包围盒 |

### 2.4 剪贴板

| ID | 场景 | 结果 |
|---|---|---|
| C1 | text/plain;charset=utf-8 文本（含中文/emoji） | 通过 |
| C2 | 1.2 MB 文本 | 通过（分块，逐字节一致） |
| C3 | image/png（320x240） | 通过；PNG 重编码后像素一致 |
| C4 | 两进程 ext-data-control 直读 | 通过（文本/大文本/PNG） |
| C5 | X11 → treeland barrier 剪贴板（文本/PNG） | 通过 |
| C6 | treeland → X11 barrier 剪贴板（文本/1.2 MB/PNG） | 通过 |
| C7 | 空剪贴板/unsupported MIME/owner 快速切换 | 单测覆盖 MIME/流错误；真实桌面待 W4 |
| C8 | 图片剪贴板优先 BMP/DIB、PNG 桥接 | 单测通过；真实桌面 `xclip`/PNG 已验证 |

### 2.5 性能（同一测试机，headless）

| 指标 | Wayland 后端 | X11 后端 |
|---|---|---|
| 2000 次 motion p50 | 518 µs | 1565 µs |
| p95 | 976 µs | 2020 µs |
| p99 | 1439 µs | 2076 µs |
| max | 1446 µs | 2107 µs |
| 逐事件 flush 注入速率 | 128k/s | 66k/s |
| 5000 事件 burst | 994k/s | 313k/s |

说明：这是合成器 capture 回调到测试程序的延迟，包含协议编解码和事件线程；
跨机 TLS/网络延迟、真实渲染和 30 min soak 在 W4 真实会话补测。

### 2.6 安全与异常

| ID | 场景 | 结果 |
|---|---|---|
| S1 | 普通 Wayland 客户端尝试 `create_capture` | 被拒绝：`permission_denied`（app_id 不是 `dde-cooperation`） |
| S2 | 未 grab 时注入键/按钮 | Wayland capture 回调 0 个键/按钮事件 |
| S3 | 非法 edges/thickness/grab 参数 | 协议错误/`InvalidArgument`（单测 + 代码路径） |
| S4 | TLS 明文/指纹缺失/不匹配 | 单测 fail-closed 通过 |
| S5 | 客户端断开/会话关闭 | 退出 grab、释放按键，服务回到未激活 |
| S6 | 恶意超长字符串/越界按钮/未知 keysym | 协议单测拒绝；注入器返回错误而非崩溃 |
| S7 | 普通客户端看到 manager 但被拒绝 | 通过；全局对象存在不等于可创建 capture |

### 2.7 真实 treeland 桌面会话（W4）

真实 DRM 会话（1920x1080、seat0、物理 Logitech 键鼠 + 内核 uinput 测试设备），
treeland 通过前缀库加载协同补丁，系统库保持原版（greeter 不受影响）；
`dde-cooperation 1.2.10` 已安装。

| 项 | 结果 |
|---|---|
| 抓取期间键/按钮/滚轮/指针 | `KeyPress/KeyRelease/Wheel/ButtonPress/ButtonRelease/PointerMotion` 全部到达捕获端（一次 grab 内 26 事件） |
| 物理键位矩阵 | 字母/数字/F1–F12/方向/编辑键/PrintScreen/媒体键、Shift/Ctrl/Alt/Super/AltGr、Caps/Num Lock、死键、ISO_Left_Tab、Unicode spare keycode：通过（前一轮真实会话） |
| 按键重复 | 按住 z 1.1–1.5s → 24 次重复 `KeyPress`，`keysym=0x7a`，delay 300ms / rate 25Hz |
| IME 组合/提交 | fcitx5 wayland 前端 + wbx 五笔：`preedit t→tr→trn→trnt`，空格 `commit_string("我")`；Wayland text-input v2 协议 trace 与 Qt 应用日志同时证实 |
| IME + grab | grab 期间输入 n/i 仅到达捕获端，应用预编辑保持 `zh`；ungrab 后预编辑保留、继续组合，Esc 清空后 `trnt`+空格正常提交“我” |
| 剪贴板 | 文本 34 KB 中文/emoji md5 一致；PNG 像素一致（前一轮真实会话） |
| 生命周期/安全 | 100 次 grab/ungrab fd 8→8；未 grab 时 0 泄漏；普通客户端 `create_capture` 被拒（前一轮真实会话） |
| 性能（capture 回调延迟） | p50 520 µs / p95 966 µs / p99 1008 µs / max 1030 µs；逐事件注入 142.7k/s；5000 事件 burst 754k/s |
| 光标 | grab 期间 screencopy overlay 中无光标；ungrab 后逻辑可见性恢复，视觉上在首次指针移动后重现（组合器光标层刷新策略，不影响输入） |
| soak | 120 次 grab→注入→ungrab 循环（约 9 min）：见 2.8 |

环境限制（测试镜像问题，不计入产品缺陷）：

- **pinyin 词库缺失**：镜像无 `/usr/share/fcitx5/pinyin/dictionaries`，pinyin 引擎
  无候选词；改用 wbx 五笔表输入（词库在 `/usr/share/libime/`）完成 IME 验证。
- **搜狗面板服务崩溃**：`com.cpis.panel` 启动即退出（status 1），搜狗引擎无法组合，
  且按键处理被拖慢到 ~400ms/键；属测试镜像的输入法环境缺陷。
- 图形会话最初为手工 PAM 会话（`systemd-run --property=PAMName=login`）；DDM
  另走单一合成器架构（greeter 的 `/usr/bin/treeland --lockscreen`，用户 `dde`，
  登录后直接转为用户会话合成器，不启动用户级 `treeland.service`）。因此协同
  补丁需通过 deb 安装到系统 `/usr` 才能同时覆盖 greeter 与用户会话；前缀库/用户
  drop-in 只适用于手工会话。DDM 路径已按此验证通过（见 2.9）。
- `TREELAND_COOPERATION_CAPTURE_VIRTUAL=1` 仅 headless 性能用例需要；真实会话
  的 uinput 按键/指针走物理设备路径，与该变量无关。
- **缺少 DDE 全局快捷键组件**：镜像只安装 dde-shell，没有 dde-launcher 和任务
  切换器，Super/Alt+Tab 没有可见响应；抓取期间 Super（0xffeb、mods=0x8）仍正常
  到达捕获端，说明是桌面组件缺失而非协同链路问题。

### 2.8 真实会话 soak

120 次 `monitor grab 4s → 注入按键 → ungrab` 循环（约 9 min），每次要求捕获端至少
收到按键按下/释放；监控 treeland 进程存活与 fd 数。结果：

| 项 | 结果 |
|---|---|
| 完成次数 | 120 次（11:06:31 结束） |
| 失败 | `fails=1`，仅第 1 轮：上一轮测试残留的 monitor 仍占用 grab，新 capture 收到 `SEAT_BUSY` 后退出；第 2–120 轮全部通过 |
| treeland | 全程存活，PID 不变（59580），无崩溃/重启 |
| fd | i=20/40/60/80/100/120 检查点均稳定在 120，无泄漏 |

### 2.9 DDM 登录路径（deb 安装）

前缀构建库把资源/插件路径编译到 `~/work/fork/prefix`，系统级覆盖会破坏 greeter
渲染；改为标准 deb 安装（`/usr` 前缀）后问题消失：

1. `treeland-protocols`：在 `~/work/fork/treeland-protocols` 执行
   `dpkg-buildpackage -b -uc -us` 得到 0.9.1 deb（含
   `dde/treeland-cooperation-unstable-v1.xml`），`sudo dpkg -i` 安装。
2. `treeland`：在 `~/work/repo/treeland`（含协同补丁）执行
   `DEB_BUILD_OPTIONS="parallel=16 nocheck" dpkg-buildpackage -b -uc -us -d -nc`；
   `nocheck` 跳过无显示环境下 75/89 超时的自带 CTest，`-nc` 复用已编译产物。
   安装 `treeland`/`treeland-data`/`treeland-wayland-session`/
   `treeland-wallpaper-factory` 四个 deb。
3. `systemctl restart ddm` 后 greeter 正常渲染；root 连接
   `/run/treeland/wayland-0` 的 `wayland-info` 可见
   `treeland_cooperation_manager_v1`。
4. 登录：锁屏右侧 uzero 头像下方的箭头，点击后 DDM 直接
   “Successfully logged in user”，无密码提示，VT 切到 3 进入桌面。
5. 桌面会话 `wayland-info` 同样可见 manager；deskmesh 选择 wayland 后端。

| 项 | 结果 |
|---|---|
| 抓取 | 一次 grab 收到 `KeyPress/KeyRelease keysym=0x7a`（events=2） |
| 按键重复 | 按住 z 1.5s → 27 次 KeyPress，全部 `keysym=0x7a`，无 0x2e |
| IME | fcitx5 wbx：preedit t→tr→trn→trnt，空格 `commit='我'`、应用 `TEXT:我`（需 `fcitx5-remote -s wbx`） |
| soak | 20+10 次 grab→注入→ungrab：仅每轮第 1 次启动竞争（注入早于 grab 就绪）失败，其余通过；treeland PID 不变，fd 152–155 无增长 |
| 资源路径 | 库/插件/翻译均来自 `/usr`，greeter 与桌面渲染正常 |

注意：本镜像 DDM 对该用户免密；锁屏未显示头像时先用 `pgrep -x treeland` 确认
greeter 进程再截图定位。uinput 在 greeter 下用相对移动 + `click`，绝对指针设备
不被 libinput 当作可移动指针。

### 2.10 锁屏/VT 切换时的抓取撤销（L1）

**发现（修复前）**：`loginctl lock-session` 或 VT 切换进入锁屏后，协同 capture 仍
保持 grabbed；锁屏期间注入的按键继续被捕获端收到（实测注入 `a` 后 monitor 记录
`KeyPress/KeyRelease keysym=0x61`），存在锁屏输入（含密码）泄漏风险。

**修复（treeland 补丁）**：

- 新增 `WCooperationManagerV1::setSessionLocked(bool)`：锁定即对所有 capture
  调用 `revoke()`，发送 `grab_state(lost)`、恢复光标、补发仍按下的键/按钮 release；
- 锁屏期间 `grab` 请求直接回 `grab_state(lost)`，事件过滤与边缘检测全部短路；
- `SessionSeatManager` 连接 `Session::lock/unlock`（logind Lock 信号，VT 切换同样
  触发），解锁后允许重新 grab。

| 场景 | 修复前 | 修复后 |
|---|---|---|
| 锁屏时 grab | 保持 grabbed，无 Lost | 立即 `grabstate 2 (Lost)` |
| 锁屏期间注入 `a` | monitor 收到 KeyPress/Release | monitor 0 事件 |
| 解锁后 | — | 新 grab 正常，收到 `KeyPress/KeyRelease keysym=0x7a` |
| VT 切走 | 进入锁屏，grab 不撤销 | 立即 Lost，0 事件；切回解锁后可重新 grab |

## 3. 跨端 barrier 端到端

真实 `ServerSession`/`ClientSession` + TLS：

| 方向 | 结果 |
|---|---|
| treeland → X11 | Xvfb `xev` 收到 KeyPress b、左键按下/释放、滚轮；指针到 (649,60) |
| X11 → treeland | treeland capture 收到 motion、ButtonPress/Release、KeyPress b、Wheel dy=1 |
| X11 ↔ treeland 剪贴板 | 文本/PNG 双向通过；1.2 MB 文本逐字节一致 |
| 连接/断开/重连 | 会话停止后 grab 清理；重连由单元测试覆盖 |

## 4. 本轮发现与修复

1. **Wayland Unicode 注入静默失败**：原实现假设 keymap 中存在
   `key <spare>` 定义，实际 xkbcommon 序列化不会为无符号 keycode 生成该
   定义。改为向 `xkb_symbols` 块插入临时 `key <spare> { [ keysym ] };`，
   释放时恢复基础 keymap。
2. **Wayland 死键/ISO_Left_Tab 无 level-0 keycode**：同样走 spare keycode，
   不再返回 `NotSupported` 静默丢弃。
3. **X11 Unicode/死键/shifted-level keysym**：新增空闲 keycode 发现与
   `XChangeKeyboardMapping` 临时映射，释放/`releaseAll`/析构恢复，覆盖
   中文/emoji。
4. **treeland 自动重复**：grab 不再停止 key repeat；重复定时器在 grab 时经
   `filterKeyRepeat` 转发 press，release 仅本地消费；ungrab/cleanup 停止定时器。
5. **抓取时按键重复丢失（W4 发现）**：`on_keyboard_key` 在启动重复计时器之前就
   被 `filterKey` 提前返回，grab 期间重复定时器从未启动，捕获端只能收到一次按下。
   修复：把重复状态跟踪移到协同过滤之前，计时器回调先调用 `filterKeyRepeat`
   转发（不再要求本地有焦点窗口才能转发），未消费时才回落本地投递。
6. **重复事件 keysym 错误（W4 发现）**：`handleKeyRepeat` 把调用方传入的
   `nativeScanCode()`（已是 XKB keycode）再次 +8，重复事件被解析成 `.`（0x2e）
   而不是原键 `z`（0x7a）。修复：直接使用该 keycode 查 keysym，线上发送
   `keycode - 8`（evdev code，与 `handleKey` 一致）。
   （headless 虚拟键盘无 repeat_info，真实物理键盘路径由 W4 验证。）
7. **锁屏/VT 切换时抓取未撤销（L1 发现）**：协同 grab 在会话锁定后仍保持，
   锁屏输入（可能含密码）继续转发给捕获端。修复：`setSessionLocked()` 撤销所有
   grab 并发送 `grab_state(lost)`；锁屏期间拒绝新 grab、事件过滤/边缘检测短路；
   `SessionSeatManager` 连接 `Session::lock/unlock`。见 2.10。

## 5. 未覆盖 / 后续

- 多显示器/负坐标/分数缩放的真实环境验证（当前单屏 1920x1080）。
- DDE 全局快捷键的 GUI 效果需要完整桌面组件（dde-launcher、任务切换器）；当前
  镜像只有 dde-shell，协议层 Super/Alt/Ctrl 透传已通过，GUI 级待完整镜像验证。
- 跨机 TLS/网络延迟与抖动、断网重连的真实链路压测。
- DDM 登录路径已通过 deb 安装验证（见 2.9）：DDM 单一合成器要求补丁装到系统
  `/usr`；前缀库 + 用户 drop-in 只适用于手工 PAM 会话。treeland 自带 CTest 在
  打包环境无显示，构建时用 `nocheck` 跳过；完整回归应在有合成器的环境单独跑。
- 当前测试机状态：已安装 patched `treeland 0.12.2` deb 与 `treeland-protocols`
  （含协同 XML），DDM 登录后即为 patched 合成器；原版库备份与移出的 drop-in 在
  `~/work/fork/rollback-20261205/` 与 `~/tmp/dde-cooperation/handoff-20261205/`。
  需要回滚时重装发行版原版 treeland 包或还原备份库。
- Windows 真机与双机互操作（M4）仍待硬件。

### 5.1 建议复测（尚未执行）

L1（grab 期间锁屏/VT 切换）已完成，见 2.10；挂起恢复仍未测（避免远程休眠）。

| ID | 场景 | 预期 |
|---|---|---|
| I1 | 输入法候选窗打开时 grab/ungrab、点击候选词 | 抓取期间点击只到捕获端；ungrab 后候选窗可点选并提交 |
| I2 | 输入法开启时中键粘贴/剪贴板同步 | 粘贴内容正确，不与预编辑状态冲突 |
| P7 | 触摸板双指滚动/手势、指针热插拔 | axis/手势语义与桌面一致；热插拔不丢 grab |
| C9 | grab/会话切换期间剪贴板 owner 切换 | 新 owner 内容可读，旧传输中止不崩溃 |
| E10 | 多屏交界处边缘带、负坐标 | 只在配置边触发，坐标按布局换算 |

## 6. 复现命令（测试机）

```bash
# headless treeland
rt=$HOME/tmp/dde-cooperation/xdg-boundary
mkdir -p "$rt" && chmod 700 "$rt"
XDG_RUNTIME_DIR="$rt" WLR_BACKENDS=headless WLR_RENDERER=pixman \
WLR_LIBINPUT_NO_DEVICES=1 TREELAND_COOPERATION_CAPTURE_VIRTUAL=1 \
dbus-run-session -- ~/work/repo/treeland/build/src/treeland

# 后端边界（按方向选择 DESKMESH_BACKEND/DISPLAY/WAYLAND_DISPLAY）
XDG_RUNTIME_DIR="$rt" WAYLAND_DISPLAY=wayland-0 XDG_SESSION_TYPE=wayland \
DESKMESH_BACKEND=wayland TREELAND_COOPERATION_CAPTURE_VIRTUAL=1 \
~/tmp/dde-cooperation-wayland/build/tests/barrier/boundary_probe keyboard

DISPLAY=:99 DESKMESH_BACKEND=x11 \
~/tmp/dde-cooperation-wayland/build/tests/barrier/boundary_probe keyboard

# 跨端 barrier（server treeland / client X11；反向交换环境）
~/tmp/dde-cooperation-wayland/build/tests/barrier/barrier_e2e setup <dir>
~/tmp/dde-cooperation-wayland/build/tests/barrier/barrier_e2e server <dir> <port-file> 8
DISPLAY=:99 DESKMESH_BACKEND=x11 \
~/tmp/dde-cooperation-wayland/build/tests/barrier/barrier_e2e client <dir> <port> 8
```

### 6.1 真实会话工具

真实会话工具位于测试机工作树（`~/tmp/dde-cooperation-wayland/tests/barrier/`、
`~/tmp/dde-cooperation/treeland-edit/`，不进入单元测试套件）：

```bash
INJ=~/tmp/dde-cooperation-wayland/tests/barrier/uinput_inject
MON=~/tmp/dde-cooperation-wayland/build/tests/barrier/boundary_probe

# 内核 uinput 注入（对合成器等同物理设备，需 sudo）
sudo $INJ key 0x7a 40           # 按住 z 40ms（含自动重复）
sudo $INJ combo 0xffe9 0xff09   # Alt+Tab
sudo $INJ type w2               # 输入文本
sudo $INJ mouse 300 200         # 相对移动
sudo $INJ click                 # 左键单击

# 真实会话 capture：grab 4s 并打印捕获事件
$MON monitor 4

# 浸泡 / 热键脚本（脚本内已设置 XDG_RUNTIME_DIR、DISPLAY、WAYLAND_DISPLAY、DBUS）
bash ~/tmp/soak/soak.sh
bash ~/tmp/hotkey.sh

# greeter/会话截图（root 连接 treeland socket）
sudo env WAYLAND_DISPLAY=/run/treeland/wayland-0 XDG_RUNTIME_DIR=/run/treeland \
  SCREENCOPY_OVERLAY=1 SCREENCOPY_OUT=/home/uzero/tmp/shot.ppm \
  ~/tmp/dde-cooperation/treeland-edit/screencopy
pnmtopng /home/uzero/tmp/shot.ppm > /home/uzero/tmp/shot.png
```

注意：`uinput_inject` 每次调用创建/销毁名为 `coop-test-uinput` 的内核设备；
测试机保留 udev 规则 `/etc/udev/rules.d/98-coop-test.rules`（MODE 0666），
让合成器无需 uaccess ACL 即可打开该设备。

## 7. 验收覆盖对照

| 用户要求/边界域 | 覆盖用例 |
|---|---|
| 快捷键响应 | K1–K6（组合键/编辑键/媒体键/死键）、K7–K8（Unicode/布局组）、K11（Super/Alt+Tab，协议层） |
| 输入法 | K10、2.7（wbx preedit/commit、text-input v2 trace、IME 开启时的抓取隔离与恢复） |
| 输入法开启时的鼠标键盘 | K10（grab 期间按键只到捕获端、预编辑保留）、P1–P5（指针/按钮/滚轮/拖拽/warp） |
| 性能延迟 | 2.5（headless 后端对比）、2.7（真实会话 p50/p95/p99/max、注入与 burst 速率）、2.8（120 次 soak） |
| 自选边界 | E1–E9（边缘/生命周期/幂等）、K5–K9（死键/重复/锁定键）、P6（多屏待环境）、C1–C8（剪贴板）、S1–S7（权限/异常/fail-closed） |
| 跨端 | 3（treeland↔X11 双方向、剪贴板、重连） |
| DDM 登录路径 | 2.9（deb 安装、锁屏点击登录、manager、抓取/重复/IME/soak） |
| 锁屏/VT 安全边界 | 2.10（锁定即撤销 grab、锁屏输入不泄漏、解锁可重新 grab） |
| 环境限制 | 2.7（pinyin 缺词库、搜狗面板崩溃、缺 DDE 热点组件）、5（打包环境 CTest） |
