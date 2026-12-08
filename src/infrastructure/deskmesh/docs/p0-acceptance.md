# P0 验收报告：deskmesh 0.1.0（X11 后端）

- 日期：2026-11-12
- 仓库：deskmesh（自研平台层，已拷入 `src/infrastructure/deskmesh`）
- 目标：交付 P0（X11 完整可用），预留 P2（Wayland 接口/工厂）
- 许可证：GPL-3.0-or-later（纯自研，不含 barrier 代码）

## 结论

P0 全部验收项通过：

| # | 验收项 | 结果 |
|---|---|---|
| 1 | `cmake` 构建 + `xvfb-run ctest` 全绿 | ✅ 10/10 |
| 2 | `injectdemo` 在 Xvfb + `xev` 产生正确事件 | ✅ Motion/Button/Key |
| 3 | 剪贴板与 `xclip` 双向一致；INCR；回环一次 | ✅ 文本/PNG/URI/2 MiB/回调=1 |
| 4 | `layoutdump` 与 `xrandr --query` 一致 | ✅ 名称/几何/旋转/主屏 |
| 5 | `hotkeydemo` Ctrl+Alt+K 一次触发；冲突 `Conflict` | ✅ 触发=1，冲突=Conflict |
| 6 | `dpkg-buildpackage -b` 通过，三个包内容正确 | ✅ 3 个 .deb + SONAME |
| 7 | ASAN/UBSAN 无内存错误/泄漏 | ✅ 10/10 |
| 8 | `docs/integration.md` 映射表与边界说明 | ✅ 已交付 |

## 1. 接口快照

```text
include/deskmesh/
├── types.h          Status/StatusCode, InputEvent, ScreenInfo, Hotkey,
│                    ScreenEdgeConfig, MimeData, BackendCapabilities
├── input.h          IInputInjector, IInputCapture
├── clipboard.h      IClipboard
├── screenlayout.h   IScreenLayout
├── hotkey.h         IGlobalHotkey
├── factory.h        IBackend, createBackend(), backendName(),
│                    backendSelectionReason()
├── log.h            LogLevel, setLogCallback(), logMessage()
├── filelist.h       parseUriList(), makeUriList()
├── qt.h       Qt6 key/button/modifier adapters（无 Qt 链接依赖）
└── version.h        VERSION_* / ABI_VERSION
```

- 公共头文件不包含 X11/Wayland/Qt 类型；`Status`/`InputEvent` 等为纯 C++ 类型。
- `libdeskmesh.so.0`（`VERSION 0.1.0`，`SOVERSION 0`）。
- `libdeskmesh-qt.a` 仅在检测到 Qt6 Core 时构建；只使用 Qt 枚举常量，无 Qt 符号。
- 核心库 `ldd` 无 Qt/Wayland 依赖。

## 2. 后端能力矩阵

| 能力 | x11 | wayland（P0 预留） | null |
|---|---|---|---|
| inputInject | ✔ XTest | ✘ | ✘ |
| inputCapture | ✔ XInput2 raw（experimental） | ✘ | ✘ |
| clipboard | ✔ XFixes + INCR + MULTIPLE | ✘ | ✘ |
| screenLayout | ✔ XRandR | ✘ | ✘ |
| globalHotkey | ✔ XGrabKey（4 种 Lock/NumLock 组合） | ✘ | ✘ |
| screenCast | ✘（P0 不做，后续可扩展） | ✘ | ✘ |

工厂选择：`DESKMESH_BACKEND` 覆盖 → Wayland 会话探测（失败回退 X11）→ X11 → null；
原因写入日志与 `backendSelectionReason()`。P0 的 Wayland 后端是空实现，Wayland 会话实际回退
X11（XWayland）。

## 3. 阶段交付

| 阶段 | 内容 | 验证 |
|---|---|---|
| P0.1 | 仓库骨架、类型、接口、工厂、null 后端、日志、文件列表工具 | 5 组单元测试通过 |
| P0.2 | X11 注入（XTest）+ keysym 缓存 + `injectdemo` | Xvfb 注入测试 + xev 手工验证 |
| P0.3 | X11 剪贴板（XFixes/TARGETS/MULTIPLE/INCR/回环）+ `clipboardtool` | 7 个 Xvfb 剪贴板测试 |
| P0.4 | X11 布局（XRandR）、热键（XGrabKey）、捕获（XInput2）+ demo | 布局/热键/捕获 3 个测试 |
| P0.5 | 集成测试、Debian 三包、API/接入文档 | ctest 10/10、`dpkg-buildpackage` |
| P2 预留 | `src/wayland/` 空后端、libei 编译探测、工厂回退原因 | 工厂单测覆盖回退 |

## 4. 验收证据

### 4.1 构建与测试

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
xvfb-run -a ctest --test-dir build --output-on-failure
```

结果：`100% tests passed, 0 tests failed out of 10`。

测试清单：

```text
unit.types            Status/InputEvent/ScreenInfo/Hotkey/Capabilities/版本宏
unit.factory          强制 null/x11、Wayland 回退、非法 DISPLAY、未知覆盖值
unit.filelist         URI 列表编解码、.. 穿越、NUL、远端 host、相对路径
unit.log              日志回调注入/恢复
unit.qt         Qt Key/Modifier/Button 映射
x11.test_x11_inject   XTest 运动/按键/按钮/滚轮/非法参数
x11.test_x11_clipboard 文本/重启/xclip 双向/2 MiB INCR 双向/PNG/URI/MULTIPLE/回环
x11.test_x11_layout   与 xrandr --query 逐输出比较；screenAt；回调启动
x11.test_x11_hotkey   Ctrl+Alt+K 一次触发、重复 press 抑制、同进程/跨连接 Conflict
x11.test_x11_capture  raw 键/按钮/滚轮、左边缘进入计数=2
```

测试全部在独立 `xvfb-run -a` 显示中运行；需要 `xclip` 的用例在缺少时自动 skip。

### 4.2 `injectdemo` + `xev`

```sh
xvfb-run -a -s "-screen 0 1280x1024x24" sh -c '
  xev -geometry 300x200+0+0 > /tmp/xev.log & sleep 0.6
  DESKMESH_BACKEND=x11 injectdemo --move 100,100 --button 1 --text Ab --wheel 0,1
  sleep 0.5; grep -E "^(KeyPress|KeyRelease|ButtonPress|ButtonRelease|MotionNotify)" /tmp/xev.log'
```

观察到（`xev`）：

```text
1 MotionNotify
2 ButtonPress / 2 ButtonRelease     # 左键点击 + 滚轮（按钮 4）
3 KeyPress / 3 KeyRelease           # Shift+A、b
```

### 4.3 剪贴板与 `xclip`

```text
clipboardtool selftest                       -> selftest ok (30 bytes)
printf hello-from-xclip | xclip -i
clipboardtool read text/plain                -> hello-from-xclip
clipboardtool write text/plain file --hold 3 -> xclip -o 读到 hello-from-library
2 MiB 文本 write --hold 5                    -> xclip -o | wc -c = 2097155
clipboardtool watch --once + 外部 xclip -i   -> callbacks=1（本库 write 不触发回环）
```

PNG（`image/png`）与文件列表（`text/uri-list`）均与 `xclip` 双向一致；
`MULTIPLE` 请求返回文本属性，无法转换的 `image/png` 项按 ICCCM 回填 `None`；
两个 reader 并发读取 2 MiB（相同 property 名、不同 requestor 窗口）均完整收到，
INCR 状态按 `(requestor, property)` 隔离。

### 4.4 布局

```text
layoutdump:
name                  x      y  width height  scale  rot primary
screen                0      0   1280   1024   1.00    0 no

xrandr --query:
screen connected 1280x1024+0+0 0mm x 0mm
```

集成测试对每个输出名逐项比较 x/y/width/height/rotation/primary；Xvfb 不支持 primary 标记，
主屏逻辑由 `XRRGetOutputPrimary` 实现，真实会话可验证。

### 4.5 热键

```text
hotkeydemo --selftest:
register ctrl+alt+k: Ok
triggered (1)
selftest: triggers=1 (expected 1), duplicate=Conflict (expected Conflict)

hotkeydemo --conflict:
register ctrl+alt+k: Ok
second registration: Conflict
conflict detected as expected
```

### 4.6 打包

```sh
dpkg-buildpackage -b -us -uc
```

产物：

| 包 | 大小 | 关键内容 |
|---|---|---|
| `libdeskmesh0_0.1.0_amd64.deb` | 约 80.8 KB | `libdeskmesh.so.0`, `.so.0.1.0`, changelog/copyright |
| `libdeskmesh-dev_0.1.0_amd64.deb` | 约 12.9 KB | 10 个公共头、CMake config、2 个 .pc、`.so` 符号链接、qt `.a` |
| `deskmesh-tools_0.1.0_amd64.deb` | 约 22.4 KB | `injectdemo`, `clipboardtool`, `layoutdump`, `hotkeydemo` |

- `readelf -d`：`SONAME libdeskmesh.so.0`。
- `libdeskmesh0` 依赖：`libc6, libgcc-s1, libstdc++6, libx11-6, libxfixes3, libxi6,
  libxrandr2, libxtst6`（无 Qt）。
- 下游验证：以 `/tmp/deskmesh-prefix` 安装后，`find_package(deskmesh 0.1)` 得到
  `deskmesh::deskmesh` / `deskmesh::qt`；`pkg-config --cflags --libs` 正常；示例程序输出
  `version=0.1.0 backend=null`。

### 4.7 内存/X 资源

```sh
cmake -S . -B build-asan -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined ..." ...
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1 ctest --test-dir build-asan
```

结果：`100% tests passed, 0 tests failed out of 10`，无 ASAN/UBSAN/LSAN 报告。
本机未安装 valgrind；资源审计同时确认：

- 每个 X11 对象在 worker 退出时 `XCloseDisplay`；布局查询连接与监听连接分别关闭；
- 剪贴板 owner 窗口在退出时 `XDestroyWindow`；
- 未分配 font/cursor，无需释放；
- 无固定 `/tmp` 路径写入，无 shell 调用。

## 5. 已知限制

1. **Xlib 宏冲突**：同时使用 Xlib 与公共头时需先包含 Xlib；`KeyPress` 等宏会被 `types.h`
   `#undef`，之后请使用数值事件类型。详见 `docs/api.md` §1。
2. **Wayland**：P0 只预留接口/工厂；Wayland 后端能力全 false，会话回退 X11。portal 可用性
   探测与 libei/portal 实现属于 P2。
3. **输入捕获 experimental**：不跟踪键盘组/布局切换；高频率运动合并时可能漏掉边缘跳变。
4. **X11 缩放**：使用全局 `Xft.dpi/96`，不是逐输出逻辑缩放。
5. **MULTIPLE**：大对象不嵌套 INCR，转换失败项回填 `None`。
6. **剪贴板范围**：仅 CLIPBOARD，不含 PRIMARY/SECONDARY；`read()` 用空 vector 表示失败，
   与空 payload 不可区分。
7. **符号可见性**：未启用 `-fvisibility=hidden` 导出宏；ABI 固化前建议补上。
8. **热键**：键盘映射变化后不会自动重新解析 keysym，需要应用重新注册。

## 6. 下一步

1. **P1 remoteassist 接入**（另开 PR）：按 `docs/integration.md` §2 替换
   `Robot`/`QHotkey`/`Qt QClipboard`/屏幕几何；X11 功能对等后再动 Wayland 分支。
2. **P2 Wayland**：
   - 注入：libei（`pkg_check_modules(LIBEI)` 已预留）；
   - 捕获/远程桌面：`org.freedesktop.portal.RemoteDesktop`（portal 可用性探测）；
   - 剪贴板：Qt/portal/`ClipboardLoader1`；
   - 采集：`pipewiresrc` 独立可选模块（不在本库 P0 范围）。
3. **P3 dde-cooperation**：保留 barrier 独立进程，按 §3 逐能力接入；先解决剪贴板/边缘二选一，
   避免双 owner/双触发。
4. **P4 去 barrier**：用本库 + 现有隧道替换 barrier 跨端协议，消除 GPL-2.0-only 依赖。
5. **ABI 加固**：导出宏 + `-fvisibility=hidden`，补充 symbols 文件与 ABI 兼容性测试。

## 7. 复现

```sh
cd deskmesh
cmake -S . -B build && cmake --build build -j
xvfb-run -a ctest --test-dir build --output-on-failure
dpkg-buildpackage -b -us -uc
```

依赖：CMake ≥ 3.21、C++17、pkg-config、`x11 xtst xfixes xrandr xi` 开发包、GTest、
Qt6 Core 开发包（可选适配器）、`xvfb-run`、`xclip`（剪贴板对照）。
