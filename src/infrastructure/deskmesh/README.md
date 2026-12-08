# deskmesh

桌面“跨端输入 / 剪贴板共享”的通用平台组件，支持 Linux（X11，Wayland 预留）、
Windows 与 macOS。供两个应用复用：

- 远程协助：`remoteassist`（被控端注入、双向剪贴板、屏幕布局、全局热键）
- 跨端协同：`dde-cooperation`（全局输入捕获、对端注入、剪贴板、屏幕边缘切换）

本仓库**不包含 barrier 代码，也不实现跨端传输协议**；barrier 若继续使用，保持独立进程 + 独立包的适配边界。

## 当前状态

P0（X11 后端）与 Windows/macOS 原生后端已实现（不支持屏幕采集）。
**P1（三端）** 已加入输入接管、注入端状态同步和基准 keysym 语义；X11 的
CLIPBOARD/PRIMARY 双 selection 也已实现。Windows 后端已用 MinGW-w64
交叉编译验证；Windows/macOS 仍需真机验证，macOS 还需在 macOS + Xcode
Command Line Tools 环境中编译并完成权限测试。

| 能力 | X11 | Wayland (P2) | Windows | macOS |
|---|---|---|---|---|
| 键鼠注入 | XTest | libei（未实现） | `SendInput` | `CGEventPost` |
| 全局输入捕获 | XInput2 raw events（experimental，基准 keysym） | portal RemoteDesktop（未实现） | `WH_KEYBOARD_LL` / `WH_MOUSE_LL`（旁听） | `CGEventTap`（listen-only） |
| 输入接管 | P1：全屏 grab + warp 哨兵 | 未实现 | P1 已实现（待真机验证） | P1 已实现（待真机验证） |
| 注入端状态 | P1：`releaseAll`/修饰/锁键同步 | 未实现 | P1 已实现（待真机验证） | P1 已实现（待真机验证） |
| 剪贴板 | XFixes + INCR + MULTIPLE | Qt/portal/ClipboardLoader1（未实现） | Win32 Clipboard / CF_HDROP | `NSPasteboard` |
| PRIMARY 剪贴板 | M5：与 CLIPBOARD 独立的 owner/INCR/回调 | 未实现 | 不适用 | 不适用 |
| 屏幕布局 | XRandR | wl_output（未实现） | `EnumDisplayMonitors` | CoreGraphics displays |
| 全局热键 | XGrabKey | portal GlobalShortcuts（未实现） | `RegisterHotKey` | Carbon `RegisterEventHotKey` |
| 屏幕采集 | P0 不实现 | P0 不实现 | 不实现 | 不实现 |

后端选择顺序：

- Linux：`DESKMESH_BACKEND` 覆盖 → Wayland 会话探测（失败回退 X11）→ X11 → null。
- Windows：`DESKMESH_BACKEND=windows|win32|null`；默认选择 `windows`，若进程
  位于不可见的服务窗口站（非交互会话）则回退 null。
- macOS：`DESKMESH_BACKEND=macos|cocoa|darwin|null`；默认选择 `macos`。

选择原因写入日志并可通过 `backendSelectionReason()` 获取。

### 平台权限与限制

- **macOS 注入**需要“辅助功能（Accessibility）”权限；**输入捕获**需要
  “输入监视（Input Monitoring）”权限。未授权时相应操作返回
  `PermissionDenied`，剪贴板/布局/热键不受影响。
- **Windows** 受 UIPI 限制，不能向更高完整性级别（例如以管理员运行的窗口）
  注入输入；`SendInput` 失败时返回 `PermissionDenied`/`Internal`。
- Windows 的布局与指针坐标使用进程的 DPI 视图（`GetMonitorInfo` 与
  `SendInput` 使用同一坐标系）；macOS 使用 Quartz 全局 point 坐标。
- 平台实现细节见 [docs/platforms.md](docs/platforms.md)。

## 构建与测试

依赖：

- 通用：CMake ≥ 3.21、C++17；构建测试时需要 GTest。
- Linux：pkg-config、`x11 xtst xfixes xrandr xi` 开发包、GTest；集成测试需要
  `xvfb-run`，剪贴板对照测试需要 `xclip` 或 `xsel`。
- Windows：MSVC 2019+ 或 MinGW-w64；系统库 `user32`（由 CMake 链接）。
- macOS：Xcode Command Line Tools；系统框架 Cocoa、Carbon、ApplicationServices。

```sh
# Linux
cmake -S . -B build
cmake --build build -j
ctest --test-dir build --output-on-failure

# Windows（Visual Studio 生成器）
cmake -S . -B build -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure

# macOS
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Linux 的 X11 集成测试都在独立的 `xvfb-run -a` 服务器中运行，不会触碰当前桌面
会话；未安装 `xvfb-run` 时自动禁用。Windows/macOS 的输入注入与捕获需要真实
交互式桌面，未纳入自动化集成测试；键位映射与公共逻辑由跨平台单元测试覆盖。

## 目录

```
include/deskmesh/         公共 API（无平台/Qt 类型）
src/common/               日志、keysym、布局工具、文件列表工具
src/x11/                  X11 实现（注入/剪贴板/布局/热键/捕获）
src/wayland/              P2 预留（当前为空后端）
src/win/                  Windows 实现（SendInput/钩子/剪贴板/布局/热键）
src/mac/                  macOS 实现（CGEvent/NSPasteboard/CoreGraphics/Carbon）
src/factory.cpp           会话探测与后端回退
tests/unit/               无显示环境单测（含双平台键位映射）
tests/integration/        Xvfb 集成测试
tools/                    injectdemo / clipboardtool / layoutdump / hotkeydemo
docs/                     API、接入与平台说明
```

## 文档

- [API 语义](docs/api.md)
- [接入指南：remoteassist / dde-cooperation / barrier 边界](docs/integration.md)
- [平台实现说明](docs/platforms.md)
- [P0 验收报告](docs/p0-acceptance.md)

## 打包

Linux：

```sh
dpkg-buildpackage -b -us -uc
```

生成 `libdeskmesh0`、`libdeskmesh-dev`、`deskmesh-tools` 三个包。Windows/macOS 使用
CMake 安装规则（`cmake --install`）或各自的打包流程。

## 许可证

GPL-3.0-or-later。纯自研代码，可被 GPL-3.0-or-later 的 remoteassist 与 dde-cooperation 链接。
